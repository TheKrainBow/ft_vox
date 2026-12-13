// ft_vox-launcher.exe: lists the published versions (scripts/publish-update.sh),
// installs the chosen one and starts it. Windows only (WinHTTP, CNG, GDI); the
// manifest and version logic is in Update.hpp.
//
// Everything lives in %APPDATA%\.ft_vox, so the launcher runs from anywhere:
//   versions\<1.x.y>\   one folder per installed version (installed.txt lists its files)
//   settings.cfg, worlds\, logs\   the player's own, shared by every version: the
//                      game finds them through FT_VOX_HOME (includes/Version.hpp)
//   launcher.cfg       optional `url=<base url>` (default https://vox.launcher.maagosti.fr/)
//   ft_vox-launcher.exe  the installed launcher: a downloaded one copies itself
//                      here on its first run, adds Start Menu and Desktop shortcuts and
//                      a Settings > Apps entry (uninstall: --uninstall), then starts this copy.
// Only files a version's manifest lists are ever written or deleted, inside that
// version's folder. The installed launcher updates itself when launcher.txt (the
// published launcher's sha256) names another file.
#include "Update.hpp"
#include <windows.h>
#include <windowsx.h>
#include <bcrypt.h>
#include <shellapi.h>
#include <shlobj.h>
#include <winhttp.h>
#include <algorithm>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

namespace {

constexpr const char *DEFAULT_URL = "https://vox.launcher.maagosti.fr/";
constexpr const char *INSTALLED_MANIFEST = "installed.txt";
constexpr const wchar_t *SNAPSHOT_COMMIT = L"commit.txt"; // in a snapshot's folder: the commit installed there
constexpr const wchar_t *GAME = L"ft_vox.exe", *GAME_LOG = L"ft_voxDebug.exe";
constexpr int WIDTH = 1000, HEIGHT = 520;
enum { WM_REFRESH = WM_APP, WM_STARTED };

HWND window;
std::wstring home;      // %APPDATA%\.ft_vox\ (trailing backslash)
std::wstring exeFolder; // the launcher's folder: where an older launcher put the game
std::wstring selfPath;  // this exe

// What the window shows; the worker threads change it under `mutex`.
struct Row {
	update::Version version;
	bool published = false, installed = false;
	std::string snapshot; // "<branch> <commit>" for a snapshot row (snapshots.txt), else empty
	bool outdated = false; // a snapshot whose folder holds an older commit of its branch
};
std::mutex mutex;
std::vector<Row> rows; // newest first
std::string serverVersion; // the official server's, from server.txt; empty: unknown
bool online = false, busy = true;
bool keepOpen = false; // after Play; keepOpen= in launcher.cfg
bool showSnapshots = false; // showSnapshots= in launcher.cfg; hidden ones wait in hiddenSnapshots
std::vector<Row> hiddenSnapshots;
std::wstring status = L"Looking for versions...";
float progress = -1.0f; // 0..1 while downloading
int selected = -1, scroll = 0;
// The selected version's notes (versions/<v>.md, from CHANGELOG.md), shown in place of the list.
bool showNotes = false;
std::string notesFor;           // the version they belong to
std::wstring notesTitle;        // its name as shown
std::wstring notes;             // "Loading...", the notes, or why there are none
int notesScroll = 0, notesHeight = 0; // pixels

std::wstring widen(const std::string &s) { return std::wstring(s.begin(), s.end()); } // ASCII only (safePath, parseVersion)

std::wstring fromUtf8(const std::string &s)
{
	const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
	std::wstring w(size_t(std::max(n, 0)), L'\0');
	if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
	return w;
}

void refresh() { PostMessageW(window, WM_REFRESH, 0, 0); }
void setStatus(const std::wstring &text, float p = -1.0f)
{
	{
		std::lock_guard<std::mutex> lock(mutex);
		status = text;
		progress = p;
	}
	refresh();
}

std::string readFile(const std::wstring &path)
{
	std::ifstream in(path.c_str(), std::ios::binary);
	return std::string(std::istreambuf_iterator<char>(in), {});
}

bool exists(const std::wstring &path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

std::string snapshotCommit(const Row &r) { return r.snapshot.substr(r.snapshot.find(' ') + 1); }

// Whether `row` can start from its folder as it is: its files are there and, for a
// snapshot, they are its published commit (a new push on the branch needs a download).
bool installedIn(const std::wstring &folder, const Row &row)
{
	return exists(folder + widen(INSTALLED_MANIFEST)) && exists(folder + GAME)
		&& (row.snapshot.empty() || readFile(folder + SNAPSHOT_COMMIT) == snapshotCommit(row));
}

std::string baseUrl()
{
	std::istringstream in(readFile(home + L"launcher.cfg") + "\n" + readFile(exeFolder + L"launcher.cfg"));
	std::string url = DEFAULT_URL;
	for (std::string line; std::getline(in, line);) {
		if (!line.empty() && line.back() == '\r') line.pop_back();
		if (line.rfind("url=", 0) == 0) { url = line.substr(4); break; } // home's first
	}
	if (url.empty() || url.back() != '/') url += '/';
	return url;
}

struct InternetHandle {
	void operator()(HINTERNET h) const { if (h) WinHttpCloseHandle(h); }
};
using Internet = std::unique_ptr<void, InternetHandle>;

// GET `url`; each received piece goes to `sink`, which returns false to stop.
bool httpGet(const std::string &url, const std::function<bool(const char *, size_t)> &sink, std::string &error)
{
	const std::wstring wurl = widen(url);
	wchar_t host[256], path[2048];
	URL_COMPONENTS u{};
	u.dwStructSize = sizeof(u);
	u.lpszHostName = host; u.dwHostNameLength = 256;
	u.lpszUrlPath = path; u.dwUrlPathLength = 2048;
	if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &u)) { error = "bad address " + url; return false; }
	Internet session(WinHttpOpen(L"ft_vox-launcher", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
	Internet connection(session ? WinHttpConnect(session.get(), host, u.nPort, 0) : nullptr);
	Internet request(connection ? WinHttpOpenRequest(connection.get(), L"GET", path, nullptr, WINHTTP_NO_REFERER,
		WINHTTP_DEFAULT_ACCEPT_TYPES, u.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0) : nullptr);
	if (!request || !WinHttpSendRequest(request.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)
		|| !WinHttpReceiveResponse(request.get(), nullptr)) {
		error = "cannot reach " + url + " (error " + std::to_string(GetLastError()) + ")";
		return false;
	}
	DWORD code = 0, size = sizeof(code);
	WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &size, WINHTTP_NO_HEADER_INDEX);
	if (code != 200) { error = url + " answered " + std::to_string(code); return false; }
	std::vector<char> buffer(1 << 16);
	for (;;) {
		DWORD read = 0;
		if (!WinHttpReadData(request.get(), buffer.data(), DWORD(buffer.size()), &read)) { error = "download of " + url + " cut"; return false; }
		if (read == 0) return true;
		if (!sink(buffer.data(), read)) { error = "download of " + url + " stopped"; return false; }
	}
}

// A small text file (index, manifest), at most 1 MB.
bool httpText(const std::string &url, std::string &text, std::string &error)
{
	text.clear();
	return httpGet(url, [&](const char *data, size_t n) { text.append(data, n); return text.size() < (1u << 20); }, error);
}

struct Sha256 {
	BCRYPT_ALG_HANDLE alg = nullptr;
	BCRYPT_HASH_HANDLE hash = nullptr;
	Sha256() {
		if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0)
			BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0);
	}
	~Sha256() {
		if (hash) BCryptDestroyHash(hash);
		if (alg) BCryptCloseAlgorithmProvider(alg, 0);
	}
	void add(const char *data, size_t n) { if (hash) BCryptHashData(hash, PUCHAR(data), ULONG(n), 0); }
	std::string hex() {
		unsigned char out[32] = {};
		if (!hash || BCryptFinishHash(hash, out, 32, 0) < 0) return "";
		static const char digits[] = "0123456789abcdef";
		std::string s;
		for (unsigned char b : out) { s += digits[b >> 4]; s += digits[b & 15]; }
		return s;
	}
};

std::wstring versionFolder(const std::string &name) { return home + L"versions\\" + widen(name) + L"\\"; }

std::wstring localPath(const std::wstring &folder, const std::string &path)
{
	std::wstring p = folder + widen(path);
	for (wchar_t &c : p) if (c == L'/') c = L'\\';
	return p;
}

void makeFolders(const std::wstring &path, size_t from)
{
	for (size_t i = from; (i = path.find(L'\\', i)) != std::wstring::npos; ++i)
		CreateDirectoryW(path.substr(0, i).c_str(), nullptr);
}

// Downloads files/<hash> next to `path`, checks it, then puts it in place.
// shortcut: a file shared with another installed version is downloaded again; copy it locally if downloads get slow.
bool install(const std::string &base, const std::wstring &folder, const std::string &path, const update::File &f,
	const std::function<void(uint64_t)> &onBytes, std::string &error)
{
	const std::wstring dest = localPath(folder, path), part = dest + L".part";
	makeFolders(dest, folder.size());
	HANDLE file = CreateFileW(part.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (file == INVALID_HANDLE_VALUE) { error = "cannot write " + path; return false; }
	Sha256 sha;
	uint64_t received = 0;
	bool ok = httpGet(base + "files/" + f.hash, [&](const char *data, size_t n) {
		DWORD written = 0;
		received += n;
		onBytes(n);
		sha.add(data, n);
		return received <= f.size && WriteFile(file, data, DWORD(n), &written, nullptr) && written == n;
	}, error);
	CloseHandle(file);
	if (ok && (received != f.size || sha.hex() != f.hash)) { error = path + " arrived damaged"; ok = false; }
	if (ok && !MoveFileExW(part.c_str(), dest.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
		const DWORD e = GetLastError();
		error = e == ERROR_ACCESS_DENIED || e == ERROR_SHARING_VIOLATION ? "close ft_vox first (" + path + " is in use)" : "cannot replace " + path;
		ok = false;
	}
	if (!ok) DeleteFileW(part.c_str());
	return ok;
}

// Once: an older launcher kept settings.cfg and worlds\ next to itself. Copied,
// never moved: the old folder stays as it was.
void migrate()
{
	if (exists(home + L"settings.cfg") || !exists(exeFolder + L"settings.cfg")) return;
	CopyFileW((exeFolder + L"settings.cfg").c_str(), (home + L"settings.cfg").c_str(), TRUE);
	if (exists(exeFolder + L"worlds") && !exists(home + L"worlds")) {
		std::wstring from = exeFolder + L"worlds", to = home;
		from.push_back(L'\0'); // SHFileOperation takes double-NUL-ended lists
		to.push_back(L'\0');
		SHFILEOPSTRUCTW op{};
		op.wFunc = FO_COPY;
		op.pFrom = from.c_str();
		op.pTo = to.c_str();
		op.fFlags = FOF_NO_UI;
		SHFileOperationW(&op);
	}
}

// ---- The launcher as an installed app ----

constexpr const wchar_t *UNINSTALL_KEY = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\ft_vox";

std::wstring installedExe() { return home + L"ft_vox-launcher.exe"; }
bool runningInstalled() { return lstrcmpiW(selfPath.c_str(), installedExe().c_str()) == 0; }

std::wstring shellFolder(int csidl)
{
	wchar_t path[MAX_PATH];
	return SUCCEEDED(SHGetFolderPathW(nullptr, csidl, nullptr, 0, path)) ? std::wstring(path) + L"\\" : L"";
}
std::wstring startMenuLink() { const std::wstring f = shellFolder(CSIDL_PROGRAMS); return f.empty() ? f : f + L"ft_vox.lnk"; }
std::wstring desktopLink() { const std::wstring f = shellFolder(CSIDL_DESKTOPDIRECTORY); return f.empty() ? f : f + L"ft_vox.lnk"; }

bool shortcut(const std::wstring &lnk)
{
	if (lnk.empty()) return false;
	IShellLinkW *link = nullptr;
	if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, reinterpret_cast<void **>(&link))))
		return false;
	link->SetPath(installedExe().c_str());
	link->SetWorkingDirectory(home.c_str());
	link->SetIconLocation(installedExe().c_str(), 0);
	link->SetDescription(L"ft_vox launcher");
	IPersistFile *file = nullptr;
	const bool ok = SUCCEEDED(link->QueryInterface(IID_IPersistFile, reinterpret_cast<void **>(&file))) && SUCCEEDED(file->Save(lnk.c_str(), TRUE));
	if (file) file->Release();
	link->Release();
	return ok;
}

// Settings > Apps lists the current user's entries without admin rights.
void registerApp()
{
	HKEY key;
	if (RegCreateKeyExW(HKEY_CURRENT_USER, UNINSTALL_KEY, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) return;
	auto text = [&](const wchar_t *name, const std::wstring &value) {
		RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE *>(value.c_str()), DWORD((value.size() + 1) * sizeof(wchar_t)));
	};
	text(L"DisplayName", L"ft_vox");
	text(L"Publisher", L"ft_vox");
	text(L"DisplayIcon", installedExe() + L",0");
	text(L"InstallLocation", home);
	text(L"UninstallString", L"\"" + installedExe() + L"\" --uninstall");
	const DWORD one = 1;
	for (const wchar_t *name : {L"NoModify", L"NoRepair"})
		RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE *>(&one), sizeof(one));
	RegCloseKey(key);
}

bool startProcess(const std::wstring &exe, const std::wstring &cwd, DWORD flags = 0, std::wstring command = L"")
{
	if (command.empty()) command = L"\"" + exe + L"\"";
	STARTUPINFOW si{};
	si.cb = sizeof(si);
	PROCESS_INFORMATION pi{};
	if (!CreateProcessW(exe.empty() ? nullptr : exe.c_str(), command.data(), nullptr, nullptr, FALSE, flags, nullptr, cwd.c_str(), &si, &pi))
		return false;
	CloseHandle(pi.hThread);
	CloseHandle(pi.hProcess);
	return true;
}

// A downloaded launcher: copies itself into .ft_vox, adds the shortcuts and the
// Apps entry, starts that copy and quits (true). The installed one goes on (false).
bool installIfNeeded()
{
	if (runningInstalled()) { registerApp(); return false; } // keeps the entry if it was removed by hand
	CreateDirectoryW(home.c_str(), nullptr);
	if (!CopyFileW(selfPath.c_str(), installedExe().c_str(), FALSE)) {
		MessageBoxW(nullptr, L"Cannot install ft_vox: close the ft_vox launcher, then try again.", L"ft_vox", MB_OK | MB_ICONERROR);
		return true;
	}
	registerApp();
	shortcut(startMenuLink());
	shortcut(desktopLink());
	if (!startProcess(installedExe(), home))
		MessageBoxW(nullptr, L"ft_vox is installed, but its launcher did not start: use the Start Menu.", L"ft_vox", MB_OK | MB_ICONWARNING);
	return true;
}

void deleteTree(const std::wstring &path)
{
	std::wstring from = path;
	from.push_back(L'\0');
	SHFILEOPSTRUCTW op{};
	op.wFunc = FO_DELETE;
	op.pFrom = from.c_str();
	op.fFlags = FOF_NO_UI;
	SHFileOperationW(&op);
}

// From Settings > Apps (UninstallString).
void uninstall()
{
	if (MessageBoxW(nullptr, L"Uninstall ft_vox? This removes the launcher, its shortcuts and the installed game versions.",
			L"ft_vox", MB_OKCANCEL | MB_ICONQUESTION) != IDOK)
		return;
	const std::wstring question = L"Also delete your worlds and settings?\n\nNo keeps them in " + home + L" for a later install.";
	const bool everything = MessageBoxW(nullptr, question.c_str(), L"ft_vox", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES;
	RegDeleteKeyW(HKEY_CURRENT_USER, UNINSTALL_KEY);
	DeleteFileW(startMenuLink().c_str());
	DeleteFileW(desktopLink().c_str());
	deleteTree(home + L"versions");
	// A running exe cannot delete itself: a hidden cmd does it once this one has quit.
	const std::wstring target = everything ? L"rmdir /s /q \"" + home.substr(0, home.size() - 1) + L"\""
		: L"del /q \"" + installedExe() + L"\"";
	startProcess(L"", shellFolder(CSIDL_SYSTEM), CREATE_NO_WINDOW, L"cmd.exe /c ping -n 3 127.0.0.1 >nul & " + target);
}

std::string fileSha256(const std::wstring &path)
{
	const std::string bytes = readFile(path);
	Sha256 sha;
	sha.add(bytes.data(), bytes.size());
	return sha.hex();
}

// Worker, installed launcher only: true when a newer one was put in place and started.
// A running exe can be renamed, not overwritten: this one moves aside to .old.
bool selfUpdate()
{
	const std::wstring old = installedExe() + L".old", next = installedExe() + L".new";
	DeleteFileW(old.c_str()); // left by the last update
	if (!runningInstalled()) return false;
	std::string text, error;
	if (!httpText(baseUrl() + "launcher.txt", text, error)) return false;
	const std::string hash = text.substr(0, 64);
	if (!update::isHash(hash) || hash == fileSha256(selfPath)) return false;
	setStatus(L"Updating the launcher...");
	HANDLE file = CreateFileW(next.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (file == INVALID_HANDLE_VALUE) return false;
	Sha256 sha;
	uint64_t received = 0;
	bool ok = httpGet(baseUrl() + "ft_vox-launcher.exe", [&](const char *data, size_t n) {
		DWORD written = 0;
		sha.add(data, n);
		received += n;
		return received < (64u << 20) && WriteFile(file, data, DWORD(n), &written, nullptr) && written == n;
	}, error);
	CloseHandle(file);
	ok = ok && sha.hex() == hash;
	if (ok && MoveFileExW(selfPath.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING)) {
		if (MoveFileExW(next.c_str(), selfPath.c_str(), MOVEFILE_REPLACE_EXISTING) && startProcess(selfPath, home)) {
			PostMessageW(window, WM_STARTED, 0, 0);
			return true;
		}
		MoveFileExW(old.c_str(), selfPath.c_str(), MOVEFILE_REPLACE_EXISTING); // put this one back
	}
	DeleteFileW(next.c_str());
	return false; // not fatal: this launcher still works
}

// A row's name as shown: a snapshot by its branch.
std::wstring displayName(const Row &r)
{
	return r.snapshot.empty() ? widen(r.version.name) : L"snapshot " + widen(r.snapshot.substr(0, r.snapshot.find(' ')));
}

// Selects the newest version that can join the server, else the newest version, else the
// first row; never a snapshot when a version exists. `mutex` held.
void pickDefault()
{
	update::Version s;
	const bool known = update::parseVersion(serverVersion, s);
	selected = -1;
	for (int i = 0; i < int(rows.size()); ++i)
		if (rows[i].snapshot.empty() && selected < 0) selected = i;
	for (int i = 0; i < int(rows.size()); ++i)
		if (rows[i].snapshot.empty() && known && rows[i].version.protocol == s.protocol) { selected = i; break; }
	if (selected < 0 && !rows.empty()) selected = 0;
	scroll = 0;
}

// Worker: the installed versions, then the published ones and the server's.
void loadVersions()
{
	CreateDirectoryW(home.c_str(), nullptr);
	CreateDirectoryW((home + L"versions").c_str(), nullptr);
	if (selfUpdate()) return;
	migrate();
	std::vector<Row> found;
	auto row = [&](const update::Version &v) -> Row & {
		for (Row &r : found) if (r.version.name == v.name) return r;
		found.push_back({v, false, false, {}});
		return found.back();
	};
	WIN32_FIND_DATAW entry;
	HANDLE search = FindFirstFileW((home + L"versions\\*").c_str(), &entry);
	if (search != INVALID_HANDLE_VALUE) {
		do {
			std::wstring wname = entry.cFileName;
			update::Version v;
			if ((entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && wname.size() < 16
				&& update::parseVersion(std::string(wname.begin(), wname.end()), v)
				&& exists(versionFolder(v.name) + widen(INSTALLED_MANIFEST)) && exists(versionFolder(v.name) + GAME))
				row(v).installed = true;
		} while (FindNextFileW(search, &entry));
		FindClose(search);
	}
	const std::string base = baseUrl();
	std::string text, error, server;
	std::vector<update::Version> published;
	const bool reached = httpText(base + "versions.txt", text, error) && update::parseVersions(text, published);
	for (const update::Version &v : published) {
		Row &r = row(v);
		r.version.date = v.date;
		r.published = true;
	}
	update::Version s;
	if (reached && httpText(base + "server.txt", server, error)) {
		while (!server.empty() && (server.back() == '\n' || server.back() == '\r')) server.pop_back();
		if (!update::parseVersion(server, s)) server.clear();
	} else
		server.clear();
	std::sort(found.begin(), found.end(), [](const Row &a, const Row &b) { return a.version.newerThan(b.version); });
	// Snapshots (make snapshot), one per branch: listed first with Show snapshots, never
	// picked by default. Online, the folders of snapshots the server no longer has go.
	std::string snapText;
	std::vector<update::Snapshot> snaps;
	if (!reached || !httpText(base + "snapshots.txt", snapText, error) || !update::parseSnapshots(snapText, snaps)) snaps.clear();
	std::vector<Row> snapRows;
	for (const update::Snapshot &sn : snaps) {
		const std::wstring folder = versionFolder(sn.version.name);
		Row r{sn.version, true, false, sn.branch + " " + sn.commit};
		r.installed = installedIn(folder, r);
		r.outdated = !r.installed && exists(folder + GAME);
		snapRows.push_back(r);
	}
	if (reached) {
		HANDLE old = FindFirstFileW((home + L"versions\\snapshot*").c_str(), &entry);
		if (old != INVALID_HANDLE_VALUE) {
			do {
				const std::wstring name = entry.cFileName;
				bool listed = false;
				for (const update::Snapshot &sn : snaps) listed = listed || name == widen(sn.version.name);
				if ((entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !listed && (name == L"snapshot" || name.rfind(L"snapshot-", 0) == 0))
					deleteTree(home + L"versions\\" + name);
			} while (FindNextFileW(old, &entry));
			FindClose(old);
		}
	}
	std::lock_guard<std::mutex> lock(mutex);
	rows = found;
	hiddenSnapshots = snapRows;
	if (showSnapshots) {
		rows.insert(rows.begin(), hiddenSnapshots.begin(), hiddenSnapshots.end());
		hiddenSnapshots.clear();
	}
	serverVersion = server;
	online = reached;
	busy = false;
	pickDefault();
	if (!reached) status = rows.empty() ? L"Cannot reach the update server, and nothing is installed yet."
		: L"Offline: only installed versions can start. Ctrl+R retries.";
	else status = rows.empty() ? L"No version published yet." : L"Pick a version, then Play. Ctrl+R looks for new ones.";
	refresh();
}

// Ctrl+R: fetch the published versions again, as at start. UI thread.
void reloadVersions()
{
	{
		std::lock_guard<std::mutex> lock(mutex);
		if (busy) return; // a download or a load already runs
		busy = true;
		status = L"Looking for versions...";
	}
	refresh();
	std::thread(loadVersions).detach();
}

// Worker: the notes of version `name`; dropped if another version's were asked meanwhile.
void loadNotes(std::string name)
{
	std::string text, error;
	const std::wstring shown = httpText(baseUrl() + "versions/" + name + ".md", text, error) && !text.empty()
		? fromUtf8(text) : L"No notes for this version.";
	std::lock_guard<std::mutex> lock(mutex);
	if (notesFor == name) notes = shown;
	refresh();
}

// launcher.cfg in .ft_vox: its lines, <key>= replaced. UI thread.
void saveOption(const std::string &key, bool on)
{
	std::istringstream in(readFile(home + L"launcher.cfg"));
	std::string out;
	for (std::string line; std::getline(in, line);)
		if (line.rfind(key + "=", 0) != 0) out += line + "\n";
	std::ofstream((home + L"launcher.cfg").c_str(), std::ios::binary) << out << key << "=" << (on ? 1 : 0) << "\n";
}

bool startGame(const std::wstring &folder, bool withLog)
{
	std::wstring command = L"\"" + folder + (withLog ? GAME_LOG : GAME) + L"\"";
	std::wstring data = home.substr(0, home.size() - 1);
	SetEnvironmentVariableW(L"FT_VOX_HOME", data.c_str()); // inherited by the game
	STARTUPINFOW si{};
	si.cb = sizeof(si);
	PROCESS_INFORMATION pi{};
	if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, 0, nullptr, folder.c_str(), &si, &pi)) return false;
	CloseHandle(pi.hThread);
	CloseHandle(pi.hProcess);
	return true;
}

// Worker: brings version `row` up to its manifest (installing it if needed), then starts it.
void play(Row row, bool withLog)
{
	const std::string name = row.version.name;
	const std::wstring folder = versionFolder(name), installedFile = folder + widen(INSTALLED_MANIFEST);
	const std::string base = baseUrl();
	update::Manifest installed, wanted;
	if (!update::parse(readFile(installedFile), installed)) installed = update::Manifest();
	std::string text, error;
	setStatus(L"Checking " + widen(name) + L"...");
	bool ok = true;
	if (row.published && httpText(base + "versions/" + name + ".txt", text, error) && update::parse(text, wanted)) {
		for (const auto &entry : wanted.files) {
			std::string lower = entry.first;
			for (char &c : lower) c = char(std::tolower((unsigned char)c));
			if (lower == INSTALLED_MANIFEST) { ok = false; error = "the manifest of " + name + " names installed.txt"; }
		}
		CreateDirectoryW(folder.c_str(), nullptr);
		const update::Plan plan = ok ? update::plan(installed, wanted, [&](const std::string &path, uint64_t size) {
			WIN32_FILE_ATTRIBUTE_DATA d;
			return GetFileAttributesExW(localPath(folder, path).c_str(), GetFileExInfoStandard, &d)
				&& (uint64_t(d.nFileSizeHigh) << 32 | d.nFileSizeLow) == size;
		}) : update::Plan();
		uint64_t total = 0, received = 0;
		for (const std::string &path : plan.download) total += wanted.files.at(path).size;
		size_t done = 0;
		for (const std::string &path : plan.download) {
			const std::wstring label = L"Downloading " + widen(name) + L": " + std::to_wstring(++done) + L"/"
				+ std::to_wstring(plan.download.size()) + L"  " + widen(path);
			setStatus(label, total ? float(received) / float(total) : 0.0f);
			const update::File &f = wanted.files.at(path);
			if (!install(base, folder, path, f, [&](uint64_t n) {
					received += n;
					std::lock_guard<std::mutex> lock(mutex);
					progress = total ? float(received) / float(total) : 0.0f;
					refresh();
				}, error)) { ok = false; break; }
			installed.files[path] = f;
		}
		if (ok) {
			for (const std::string &path : plan.remove) {
				DeleteFileW(localPath(folder, path).c_str());
				installed.files.erase(path);
			}
			installed.version = wanted.version;
			if (!row.snapshot.empty())
				std::ofstream((folder + SNAPSHOT_COMMIT).c_str(), std::ios::binary) << snapshotCommit(row);
		}
		// What is on disk now, also after a failure: the next try fetches only the rest.
		std::ofstream(installedFile.c_str(), std::ios::binary) << update::write(installed);
	} else if (!row.installed) {
		ok = false;
		if (error.empty()) error = "the manifest of " + name + " is unreadable";
	}
	// Offline, or the server lost that version: an installed one still starts as it is.
	if (ok || (row.installed && exists(folder + GAME))) {
		setStatus(L"Starting " + widen(name) + L"...");
		if (startGame(folder, withLog)) {
			bool stay;
			{
				std::lock_guard<std::mutex> lock(mutex);
				stay = keepOpen;
				busy = false;
				for (Row &r : rows) if (r.version.name == name) r.installed = true, r.outdated = false;
			}
			if (stay) setStatus(L"Started " + widen(name) + L".");
			else PostMessageW(window, WM_STARTED, 0, 0);
			return;
		}
		error = "cannot start " + std::string(withLog ? "ft_voxDebug.exe" : "ft_vox.exe");
	}
	{
		std::lock_guard<std::mutex> lock(mutex);
		busy = false;
		for (Row &r : rows) if (r.version.name == name) r.installed = installedIn(folder, r);
	}
	setStatus(L"Failed: " + widen(error));
}

// ---- Drawing: blocky textures and a pixel title, the game's look ----

COLORREF shade(COLORREF c, int d)
{
	auto ch = [d](int v) { return BYTE(std::clamp(v + d, 0, 255)); };
	return RGB(ch(GetRValue(c)), ch(GetGValue(c)), ch(GetBValue(c)));
}

struct Look {
	HBRUSH dirt, header, accent, stone, stoneHover, play, playHover, disabled;
	HFONT text, bold, small;
} look;

void fill(HDC dc, RECT r, HBRUSH brush, POINT origin = {0, 0})
{
	SetBrushOrgEx(dc, origin.x, origin.y, nullptr);
	FillRect(dc, &r, brush);
}

void frame(HDC dc, RECT r, COLORREF c, int width = 2)
{
	HBRUSH b = CreateSolidBrush(c);
	for (int i = 0; i < width; ++i) {
		FrameRect(dc, &r, b);
		InflateRect(&r, -1, -1);
	}
	DeleteObject(b);
}

// Text with the game's drop shadow.
void text(HDC dc, const std::wstring &s, RECT r, COLORREF c, HFONT font, UINT align = DT_LEFT)
{
	SelectObject(dc, font);
	RECT shadow = r;
	OffsetRect(&shadow, 2, 2);
	SetTextColor(dc, RGB(30, 30, 30));
	DrawTextW(dc, s.c_str(), -1, &shadow, align | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
	SetTextColor(dc, c);
	DrawTextW(dc, s.c_str(), -1, &r, align | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
}

// "ft_vox" in 5x7 blocks, grass on top of each letter.
void title(HDC dc, int x, int y, int block)
{
	static const char *glyphs[] = {
		"  ##  #   ####  #    #    #    #   ", // f
		" #    #   ####  #    #    #  #  ## ", // t
		"                              #####", // _
		"          #   ##   ##   # # #   #  ", // v
		"           ### #   ##   ##   # ### ", // o
		"          #   # # #   #   # # #   #", // x
	};
	HBRUSH light = CreateSolidBrush(RGB(240, 240, 240)), dark = CreateSolidBrush(RGB(0, 0, 0));
	for (int g = 0; g < 6; ++g)
		for (int pass = 0; pass < 2; ++pass)
			for (int row = 0; row < 7; ++row)
				for (int col = 0; col < 5; ++col) {
					if (glyphs[g][row * 5 + col] != '#') continue;
					const int off = pass == 0 ? block / 2 : 0;
					RECT r{x + g * 6 * block + col * block + off, y + row * block + off, 0, 0};
					r.right = r.left + block;
					r.bottom = r.top + block;
					FillRect(dc, &r, pass == 0 ? dark : light);
				}
	DeleteObject(light);
	DeleteObject(dark);
}

// Layout.
constexpr RECT LIST{32, 150, 700, 440};
constexpr int ROW_H = 40, VISIBLE_ROWS = (LIST.bottom - LIST.top - 8) / ROW_H;
constexpr RECT PLAY{732, 250, 968, 314}, PLAY_LOG{732, 326, 968, 370}, KEEP_OPEN{732, 384, 968, 408},
	UNINSTALL{732, 418, 968, 456}, CHANGES{732, 150, 968, 188},
	SHOW_SNAPSHOTS{LIST.right - 190, LIST.top - 30, LIST.right, LIST.top - 4};
POINT mouse{-1, -1};

bool inside(const RECT &r, POINT p) { return p.x >= r.left && p.x < r.right && p.y >= r.top && p.y < r.bottom; }
RECT rowRect(int visibleIndex) { return {LIST.left + 4, LIST.top + 4 + visibleIndex * ROW_H, LIST.right - 4, LIST.top + 4 + (visibleIndex + 1) * ROW_H - 2}; }

void button(HDC dc, RECT r, const std::wstring &label, bool primary, bool enabled)
{
	const bool hover = enabled && inside(r, mouse);
	fill(dc, r, !enabled ? look.disabled : primary ? (hover ? look.playHover : look.play) : (hover ? look.stoneHover : look.stone), {r.left, r.top});
	frame(dc, r, RGB(0, 0, 0), 2);
	RECT inner = r;
	InflateRect(&inner, -2, -2);
	frame(dc, inner, hover ? RGB(255, 255, 255) : shade(RGB(160, 160, 160), primary ? 20 : 0), 1);
	text(dc, label, r, enabled ? RGB(255, 255, 255) : RGB(150, 150, 150), primary ? look.bold : look.text, DT_CENTER);
}

void checkbox(HDC dc, RECT r, const std::wstring &label, bool on)
{
	RECT box{r.left, r.top + 3, r.left + 18, r.top + 21};
	HBRUSH boxBack = CreateSolidBrush(RGB(28, 22, 18));
	FillRect(dc, &box, boxBack);
	DeleteObject(boxBack);
	frame(dc, box, inside(r, mouse) ? RGB(255, 255, 255) : RGB(170, 170, 170), 1);
	if (on) {
		RECT tick = box;
		InflateRect(&tick, -4, -4);
		fill(dc, tick, look.accent);
	}
	text(dc, label, {box.right + 10, r.top, r.right, r.bottom}, RGB(230, 230, 230), look.small);
}

// The notes, wrapped, scrolled by notesScroll. A line not starting with a bullet is a heading.
void drawNotes(HDC dc)
{
	const RECT area{LIST.left + 16, LIST.top + 10, LIST.right - 16, LIST.bottom - 10};
	HRGN clip = CreateRectRgn(area.left, area.top, area.right, area.bottom);
	SelectClipRgn(dc, clip);
	int y = area.top - notesScroll;
	std::wistringstream in(notes);
	for (std::wstring line; std::getline(in, line);) {
		if (!line.empty() && line.back() == L'\r') line.pop_back();
		if (line.empty()) { y += 10; continue; }
		const bool heading = line[0] != L'\x2022' && line[0] != L'-';
		SelectObject(dc, heading ? look.text : look.small);
		RECT r{area.left + (heading ? 0 : 12), y, area.right, y};
		const UINT flags = DT_WORDBREAK | DT_NOPREFIX;
		DrawTextW(dc, line.c_str(), -1, &r, flags | DT_CALCRECT);
		RECT shadow = r;
		OffsetRect(&shadow, 2, 2);
		SetTextColor(dc, RGB(30, 30, 30));
		DrawTextW(dc, line.c_str(), -1, &shadow, flags);
		SetTextColor(dc, heading ? RGB(255, 255, 255) : RGB(225, 225, 225));
		DrawTextW(dc, line.c_str(), -1, &r, flags);
		y = r.bottom + (heading ? 4 : 2);
	}
	notesHeight = y + notesScroll - area.top;
	SelectClipRgn(dc, nullptr);
	DeleteObject(clip);
}

void paint(HDC dc)
{
	std::lock_guard<std::mutex> lock(mutex);
	SetBkMode(dc, TRANSPARENT);
	fill(dc, {0, 0, WIDTH, HEIGHT}, look.dirt);
	fill(dc, {0, 0, WIDTH, 112}, look.header);
	fill(dc, {0, 112, WIDTH, 118}, look.accent); // a grass edge under the header
	title(dc, 32, 22, 9);

	// What is on this PC: a version not listed here downloads on Play.
	const update::Version *latest = nullptr;
	for (const Row &r : rows) if (r.published && r.snapshot.empty()) { latest = &r.version; break; }
	if (!online && !busy) text(dc, L"Offline", {600, 56, 968, 80}, RGB(200, 200, 200), look.small, DT_RIGHT);
	update::Version server;
	const bool knowServer = update::parseVersion(serverVersion, server);
	text(dc, knowServer ? L"Server runs " + widen(serverVersion) : L"Server version unknown", {600, 80, 968, 104},
		RGB(220, 220, 220), look.small, DT_RIGHT);

	// The versions, or the selected one's notes.
	HBRUSH panel = CreateSolidBrush(RGB(28, 22, 18)), pick = CreateSolidBrush(RGB(70, 60, 50));
	FillRect(dc, &LIST, panel);
	frame(dc, LIST, RGB(0, 0, 0), 2);
	text(dc, showNotes ? L"Changes in " + notesTitle : L"Versions", {LIST.left, LIST.top - 30, LIST.right, LIST.top - 4},
		RGB(255, 255, 255), look.bold);
	if (showNotes) drawNotes(dc);
	for (int i = 0; !showNotes && i < VISIBLE_ROWS && scroll + i < int(rows.size()); ++i) {
		const Row &row = rows[size_t(scroll + i)];
		RECT r = rowRect(i);
		if (scroll + i == selected) { FillRect(dc, &r, pick); frame(dc, r, RGB(255, 255, 255), 1); }
		else if (inside(r, mouse)) frame(dc, r, RGB(110, 100, 90), 1);
		RECT name = r;
		name.left += 12;
		text(dc, row.snapshot.empty() ? widen(row.version.name) : L"snapshot", name, RGB(255, 255, 255), look.bold);
		RECT date = r;
		date.left += 100;
		text(dc, widen(row.version.date + (row.snapshot.empty() ? "" : "  " + row.snapshot)), date, RGB(160, 160, 160), look.small);
		std::wstring tags;
		COLORREF tagColor = RGB(170, 255, 140);
		if (knowServer && row.version.protocol == server.protocol) tags = L"joins the server";
		else if (knowServer) { tags = L"cannot join the server"; tagColor = RGB(150, 150, 150); }
		tags = (row.installed ? L"installed" : row.outdated ? L"update available" : L"not downloaded") + (tags.empty() ? L"" : L"  \x00B7  " + tags);
		if (latest && row.version.name == latest->name) tags = L"latest  \x00B7  " + tags;
		RECT tag = r;
		tag.right -= 12;
		text(dc, tags, tag, tagColor, look.small, DT_RIGHT);
	}
	if (!showNotes && rows.size() > size_t(VISIBLE_ROWS))
		text(dc, std::to_wstring(scroll + 1) + L"-" + std::to_wstring(std::min<int>(scroll + VISIBLE_ROWS, int(rows.size()))) + L" of "
			+ std::to_wstring(rows.size()) + L"  (wheel to scroll)", {LIST.left, LIST.bottom + 2, LIST.right, LIST.bottom + 22}, RGB(180, 180, 180), look.small);
	DeleteObject(panel);
	DeleteObject(pick);

	// Play.
	const bool canPlay = !busy && selected >= 0;
	std::wstring chosen = selected >= 0 ? displayName(rows[size_t(selected)]) : L"";
	text(dc, selected >= 0 ? L"Selected: " + chosen : L"", {PLAY.left, PLAY.top - 40, PLAY.right, PLAY.top - 8}, RGB(255, 255, 255), look.text, DT_CENTER);
	button(dc, PLAY, selected >= 0 && !rows[size_t(selected)].installed ? L"Install and play" : L"Play", true, canPlay);
	button(dc, PLAY_LOG, L"Play with debug log", false, canPlay);
	button(dc, UNINSTALL, L"Uninstall", false, canPlay && rows[size_t(selected)].installed);
	button(dc, CHANGES, showNotes ? L"Back to versions" : L"Changes", false, showNotes || selected >= 0);
	checkbox(dc, KEEP_OPEN, L"Keep the launcher open", keepOpen);
	if (!showNotes) checkbox(dc, SHOW_SNAPSHOTS, L"Show snapshots", showSnapshots);

	// Status and progress.
	text(dc, status, {32, 468, 968, 490}, RGB(230, 230, 230), look.small);
	if (progress >= 0.0f) {
		RECT bar{32, 494, 968, 506};
		HBRUSH back = CreateSolidBrush(RGB(20, 20, 20)), green = CreateSolidBrush(RGB(96, 190, 60));
		FillRect(dc, &bar, back);
		RECT done = bar;
		done.right = bar.left + LONG(float(bar.right - bar.left) * std::clamp(progress, 0.0f, 1.0f));
		FillRect(dc, &done, green);
		frame(dc, bar, RGB(0, 0, 0), 1);
		DeleteObject(back);
		DeleteObject(green);
	}
}

void startPlay(bool withLog)
{
	Row row;
	{
		std::lock_guard<std::mutex> lock(mutex);
		if (busy || selected < 0) return;
		busy = true;
		row = rows[size_t(selected)];
	}
	std::thread(play, row, withLog).detach();
	InvalidateRect(window, nullptr, FALSE);
}

// Deletes the selected version's folder; Play downloads it again. UI thread.
void uninstallSelected()
{
	std::string name;
	{
		std::lock_guard<std::mutex> lock(mutex);
		if (busy || selected < 0 || !rows[size_t(selected)].installed) return;
		name = rows[size_t(selected)].version.name;
	}
	const std::wstring question = L"Uninstall " + widen(name) + L"? Your worlds and settings stay.";
	if (MessageBoxW(window, question.c_str(), L"ft_vox", MB_OKCANCEL | MB_ICONQUESTION) != IDOK) return;
	const std::wstring folder = versionFolder(name);
	deleteTree(folder.substr(0, folder.size() - 1)); // without the trailing backslash
	const bool installed = exists(folder + widen(INSTALLED_MANIFEST)) && exists(folder + GAME); // a running game keeps its exe
	{
		std::lock_guard<std::mutex> lock(mutex);
		for (size_t i = 0; i < rows.size(); ++i) {
			if (rows[i].version.name != name) continue;
			rows[i].installed = installed;
			if (!installed && !rows[i].published) { // offline only: nothing left to show
				rows.erase(rows.begin() + long(i));
				selected = std::min(selected, int(rows.size()) - 1);
				scroll = std::max(0, std::min(scroll, int(rows.size()) - VISIBLE_ROWS));
			}
			break;
		}
	}
	setStatus(installed ? L"Could not uninstall " + widen(name) + L": close the game first." : L"Uninstalled " + widen(name) + L".");
}

// Shows or hides the snapshot rows, keeping the selection when it stays. UI thread.
void setShowSnapshots(bool on)
{
	{
		std::lock_guard<std::mutex> lock(mutex);
		const std::string keep = selected >= 0 ? rows[size_t(selected)].version.name : "";
		showSnapshots = on;
		if (on) {
			rows.insert(rows.begin(), hiddenSnapshots.begin(), hiddenSnapshots.end());
			hiddenSnapshots.clear();
		} else {
			for (const Row &r : rows) if (!r.snapshot.empty()) hiddenSnapshots.push_back(r);
			rows.erase(std::remove_if(rows.begin(), rows.end(), [](const Row &r) { return !r.snapshot.empty(); }), rows.end());
		}
		pickDefault();
		for (int i = 0; i < int(rows.size()); ++i)
			if (rows[i].version.name == keep) selected = i;
		scroll = std::clamp(scroll, std::max(0, selected - VISIBLE_ROWS + 1), std::max(0, selected));
	}
	saveOption("showSnapshots", on);
	InvalidateRect(window, nullptr, FALSE);
}

// Shows the selected version's notes, or the list again. UI thread.
void toggleNotes()
{
	std::string name;
	{
		std::lock_guard<std::mutex> lock(mutex);
		if (showNotes) showNotes = false;
		else if (selected >= 0) {
			showNotes = true;
			notesScroll = 0;
			name = notesFor = rows[size_t(selected)].version.name;
			notesTitle = displayName(rows[size_t(selected)]);
			notes = L"Loading...";
		}
	}
	if (!name.empty()) std::thread(loadNotes, name).detach();
	InvalidateRect(window, nullptr, FALSE);
}

void select(int index)
{
	{
		std::lock_guard<std::mutex> lock(mutex);
		if (busy || rows.empty()) return;
		selected = std::clamp(index, 0, int(rows.size()) - 1);
		scroll = std::clamp(scroll, std::max(0, selected - VISIBLE_ROWS + 1), selected);
	}
	if (showNotes) { // follow the selection
		showNotes = false;
		toggleNotes();
	}
	InvalidateRect(window, nullptr, FALSE);
}

LRESULT CALLBACK windowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	switch (msg) {
	case WM_ERASEBKGND:
		return 1;
	case WM_PAINT: {
		PAINTSTRUCT ps;
		HDC dc = BeginPaint(hwnd, &ps);
		HDC memory = CreateCompatibleDC(dc);
		HBITMAP canvas = CreateCompatibleBitmap(dc, WIDTH, HEIGHT);
		HGDIOBJ old = SelectObject(memory, canvas);
		paint(memory);
		BitBlt(dc, 0, 0, WIDTH, HEIGHT, memory, 0, 0, SRCCOPY);
		SelectObject(memory, old);
		DeleteObject(canvas);
		DeleteDC(memory);
		EndPaint(hwnd, &ps);
		return 0;
	}
	case WM_MOUSEMOVE:
		mouse = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
		InvalidateRect(hwnd, nullptr, FALSE);
		return 0;
	case WM_LBUTTONDOWN:
	case WM_LBUTTONDBLCLK: {
		const POINT p{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
		if (inside(PLAY, p)) startPlay(false);
		else if (inside(PLAY_LOG, p)) startPlay(true);
		else if (inside(UNINSTALL, p)) uninstallSelected();
		else if (inside(CHANGES, p)) toggleNotes();
		else if (showNotes) {}
		else if (inside(SHOW_SNAPSHOTS, p)) { if (!busy) setShowSnapshots(!showSnapshots); }
		else if (inside(KEEP_OPEN, p)) {
			bool on;
			{
				std::lock_guard<std::mutex> lock(mutex);
				on = keepOpen = !keepOpen;
			}
			saveOption("keepOpen", on);
			InvalidateRect(hwnd, nullptr, FALSE);
		}
		else
			for (int i = 0; i < VISIBLE_ROWS; ++i)
				if (inside(rowRect(i), p) && scroll + i < int(rows.size())) {
					select(scroll + i);
					if (msg == WM_LBUTTONDBLCLK) startPlay(false);
				}
		return 0;
	}
	case WM_MOUSEWHEEL: {
		std::lock_guard<std::mutex> lock(mutex);
		const int notches = GET_WHEEL_DELTA_WPARAM(wParam) / WHEEL_DELTA;
		if (showNotes)
			notesScroll = std::clamp(notesScroll - notches * 40, 0, std::max(0, notesHeight - int(LIST.bottom - LIST.top - 20)));
		else
			scroll = std::clamp(scroll - notches, 0, std::max(0, int(rows.size()) - VISIBLE_ROWS));
		InvalidateRect(hwnd, nullptr, FALSE);
		return 0;
	}
	case WM_KEYDOWN:
		if (wParam == VK_UP) select(selected - 1);
		else if (wParam == VK_DOWN) select(selected + 1);
		else if (wParam == VK_RETURN) startPlay(false);
		else if (wParam == 'R' && (GetKeyState(VK_CONTROL) & 0x8000)) reloadVersions();
		return 0;
	case WM_REFRESH:
		InvalidateRect(hwnd, nullptr, FALSE);
		return 0;
	case WM_STARTED:
		DestroyWindow(hwnd);
		return 0;
	case WM_DESTROY:
		PostQuitMessage(0);
		return 0;
	}
	return DefWindowProcW(hwnd, msg, wParam, lParam);
}

}

int WINAPI WinMain(HINSTANCE instance, HINSTANCE, LPSTR, int show)
{
	wchar_t exe[MAX_PATH];
	const DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
	exeFolder.assign(exe, n);
	exeFolder.erase(exeFolder.find_last_of(L'\\') + 1);
	wchar_t appData[MAX_PATH];
	const DWORD m = GetEnvironmentVariableW(L"APPDATA", appData, MAX_PATH);
	home = (m > 0 && m < MAX_PATH ? std::wstring(appData, m) + L"\\" : exeFolder) + L".ft_vox\\";
	selfPath.assign(exe, n);
	CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
	int argc = 0;
	LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
	const bool uninstalling = argv && argc > 1 && lstrcmpW(argv[1], L"--uninstall") == 0;
	LocalFree(argv);
	if (uninstalling) { uninstall(); return 0; }
	if (installIfNeeded()) return 0;

	look.dirt = CreateSolidBrush(RGB(74, 54, 38));
	look.header = CreateSolidBrush(RGB(36, 28, 22));
	look.accent = CreateSolidBrush(RGB(92, 160, 60));
	look.stone = CreateSolidBrush(RGB(105, 105, 105));
	look.stoneHover = CreateSolidBrush(RGB(130, 130, 140));
	look.play = CreateSolidBrush(RGB(70, 130, 50));
	look.playHover = CreateSolidBrush(RGB(88, 156, 62));
	look.disabled = CreateSolidBrush(RGB(60, 60, 60));
	look.text = CreateFontW(20, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
	look.bold = CreateFontW(24, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
	look.small = CreateFontW(17, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");

	WNDCLASSW wc{};
	wc.style = CS_DBLCLKS;
	wc.lpfnWndProc = windowProc;
	wc.hInstance = instance;
	wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
	wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1)); // launcher/launcher.rc
	wc.lpszClassName = L"ft_vox_launcher";
	RegisterClassW(&wc);
	const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
	RECT size{0, 0, WIDTH, HEIGHT};
	AdjustWindowRect(&size, style, FALSE);
	window = CreateWindowW(wc.lpszClassName, L"ft_vox launcher", style, CW_USEDEFAULT, CW_USEDEFAULT,
		size.right - size.left, size.bottom - size.top, nullptr, nullptr, instance, nullptr);
	ShowWindow(window, show);
	keepOpen = readFile(home + L"launcher.cfg").find("keepOpen=1") != std::string::npos;
	showSnapshots = readFile(home + L"launcher.cfg").find("showSnapshots=1") != std::string::npos;
	std::thread(loadVersions).detach();

	MSG msg;
	while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}
	return 0;
}
