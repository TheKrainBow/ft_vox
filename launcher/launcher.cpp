// ft_vox-launcher.exe: brings the game in its own folder up to the latest
// published build (scripts/publish-update.sh), then starts it.
// Windows only (WinHTTP, CNG); the manifest logic is in Update.hpp.
//
// The update server is https://vox.launcher.maagosti.fr/ unless launcher.cfg,
// next to the exe, has a line `url=<base url>`.
// Only files listed by a manifest are ever written or deleted: settings, worlds
// and logs of the player are left alone. The launcher does not update itself.
#include "Update.hpp"
#include <windows.h>
#include <bcrypt.h>
#include <winhttp.h>
#include <atomic>
#include <fstream>
#include <functional>
#include <memory>
#include <thread>

namespace {

constexpr const char *DEFAULT_URL = "https://vox.launcher.maagosti.fr/";
constexpr const char *INSTALLED_MANIFEST = "launcher-manifest.txt";
constexpr const wchar_t *GAME = L"ft_vox.exe", *GAME_LOG = L"ft_voxDebug.exe";
enum { ID_PLAY = 1, ID_PLAY_LOG = 2, WM_STATUS = WM_APP, WM_DONE = WM_APP + 1 };

HWND window, statusText, playButton, logButton;
std::wstring folder; // the exe's folder, with a trailing backslash
std::atomic_bool withLog{false};

std::wstring widen(const std::string &s) { return std::wstring(s.begin(), s.end()); } // ASCII only (Update::safePath)

void status(const std::wstring &text) { PostMessageW(window, WM_STATUS, 0, LPARAM(new std::wstring(text))); }

std::string readFile(const std::wstring &path)
{
	std::ifstream in(path.c_str(), std::ios::binary);
	return std::string(std::istreambuf_iterator<char>(in), {});
}

std::string baseUrl()
{
	std::istringstream in(readFile(folder + L"launcher.cfg"));
	std::string url = DEFAULT_URL;
	for (std::string line; std::getline(in, line);) {
		if (!line.empty() && line.back() == '\r') line.pop_back();
		if (line.rfind("url=", 0) == 0) url = line.substr(4);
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

std::wstring localPath(const std::string &path)
{
	std::wstring p = folder + widen(path);
	for (wchar_t &c : p) if (c == L'/') c = L'\\';
	return p;
}

bool present(const std::string &path, uint64_t size)
{
	WIN32_FILE_ATTRIBUTE_DATA d;
	if (!GetFileAttributesExW(localPath(path).c_str(), GetFileExInfoStandard, &d)) return false;
	return (uint64_t(d.nFileSizeHigh) << 32 | d.nFileSizeLow) == size;
}

// Downloads files/<hash> next to `path`, checks it, then puts it in place.
bool install(const std::string &base, const std::string &path, const update::File &f, std::string &error)
{
	const std::wstring dest = localPath(path), part = dest + L".part";
	for (size_t i = folder.size(); (i = dest.find(L'\\', i)) != std::wstring::npos; ++i)
		CreateDirectoryW(dest.substr(0, i).c_str(), nullptr);
	HANDLE file = CreateFileW(part.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (file == INVALID_HANDLE_VALUE) { error = "cannot write " + path; return false; }
	Sha256 sha;
	uint64_t received = 0;
	bool ok = httpGet(base + "files/" + f.hash, [&](const char *data, size_t n) {
		DWORD written = 0;
		received += n;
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

// The worker thread: update, then WM_DONE with 1 to start the game, 0 not to.
void run()
{
	const std::string base = baseUrl();
	const std::wstring installedFile = folder + widen(INSTALLED_MANIFEST);
	update::Manifest installed, latest;
	if (!update::parse(readFile(installedFile), installed)) installed = update::Manifest();
	status(L"Checking for updates...");
	std::string text, error;
	const bool fetched = httpGet(base + "manifest.txt", [&](const char *data, size_t n) {
		text.append(data, n);
		return text.size() < (1u << 20);
	}, error);
	const bool hasGame = GetFileAttributesW((folder + GAME).c_str()) != INVALID_FILE_ATTRIBUTES;
	const bool readable = fetched && update::parse(text, latest);
	// The launcher's own files are never the manifest's to replace (Windows ignores case).
	bool reserved = false;
	for (const auto &entry : latest.files) {
		std::string name = entry.first;
		for (char &c : name) c = char(std::tolower((unsigned char)c));
		reserved = reserved || name == INSTALLED_MANIFEST || name == "launcher.cfg" || name == "ft_vox-launcher.exe";
	}
	if (!readable || reserved) {
		if (fetched) error = "the update server sent a manifest this launcher cannot read";
		status(widen(error) + (hasGame ? L"\nStarting the installed version." : L"\nNothing installed yet: try again later."));
		Sleep(hasGame ? 2500 : 0);
		PostMessageW(window, WM_DONE, hasGame, 0);
		return;
	}
	const update::Plan plan = update::plan(installed, latest, present);
	size_t done = 0;
	bool ok = true;
	for (const std::string &path : plan.download) {
		status(L"Downloading version " + std::to_wstring(latest.version) + L": " + std::to_wstring(++done) + L"/"
			+ std::to_wstring(plan.download.size()) + L"\n" + widen(path));
		const update::File &f = latest.files.at(path);
		if (!install(base, path, f, error)) { ok = false; break; }
		installed.files[path] = f;
	}
	if (ok) {
		for (const std::string &path : plan.remove) {
			DeleteFileW(localPath(path).c_str());
			installed.files.erase(path);
		}
		installed.version = latest.version;
	}
	// What is on disk now, also after a failure: the next run fetches only the rest.
	std::ofstream(installedFile.c_str(), std::ios::binary) << update::write(installed);
	if (!ok) {
		status(L"Update failed: " + widen(error));
		PostMessageW(window, WM_DONE, 0, 0);
		return;
	}
	status(L"Version " + std::to_wstring(latest.version) + L": starting...");
	PostMessageW(window, WM_DONE, 1, 0);
}

bool startGame()
{
	std::wstring command = L"\"" + folder + (withLog ? GAME_LOG : GAME) + L"\"";
	STARTUPINFOW si{};
	si.cb = sizeof(si);
	PROCESS_INFORMATION pi{};
	if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, 0, nullptr, folder.c_str(), &si, &pi)) return false;
	CloseHandle(pi.hThread);
	CloseHandle(pi.hProcess);
	return true;
}

LRESULT CALLBACK windowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	switch (msg) {
	case WM_COMMAND:
		if (LOWORD(wParam) == ID_PLAY || LOWORD(wParam) == ID_PLAY_LOG) {
			withLog = LOWORD(wParam) == ID_PLAY_LOG;
			EnableWindow(playButton, FALSE);
			EnableWindow(logButton, FALSE);
			std::thread(run).detach();
		}
		return 0;
	case WM_STATUS: {
		std::unique_ptr<std::wstring> text(reinterpret_cast<std::wstring *>(lParam));
		SetWindowTextW(statusText, text->c_str());
		return 0;
	}
	case WM_DONE:
		if (wParam && startGame()) { DestroyWindow(hwnd); return 0; }
		if (wParam) SetWindowTextW(statusText, L"Cannot start ft_vox.exe");
		EnableWindow(playButton, TRUE);
		EnableWindow(logButton, TRUE);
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
	folder.assign(exe, n);
	folder.erase(folder.find_last_of(L'\\') + 1);

	WNDCLASSW wc{};
	wc.lpfnWndProc = windowProc;
	wc.hInstance = instance;
	wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
	wc.hbrBackground = HBRUSH(COLOR_BTNFACE + 1);
	wc.lpszClassName = L"ft_vox_launcher";
	RegisterClassW(&wc);
	window = CreateWindowW(wc.lpszClassName, L"ft_vox", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
		CW_USEDEFAULT, CW_USEDEFAULT, 480, 200, nullptr, nullptr, instance, nullptr);
	const HFONT font = HFONT(GetStockObject(DEFAULT_GUI_FONT));
	statusText = CreateWindowW(L"STATIC", L"Play: updates ft_vox in this folder if needed, then starts it.",
		WS_CHILD | WS_VISIBLE, 16, 16, 440, 60, window, nullptr, instance, nullptr);
	playButton = CreateWindowW(L"BUTTON", L"Play", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
		16, 100, 200, 40, window, HMENU(ID_PLAY), instance, nullptr);
	logButton = CreateWindowW(L"BUTTON", L"Play with performance log", WS_CHILD | WS_VISIBLE,
		232, 100, 216, 40, window, HMENU(ID_PLAY_LOG), instance, nullptr);
	for (HWND h : {statusText, playButton, logButton}) SendMessageW(h, WM_SETFONT, WPARAM(font), TRUE);
	ShowWindow(window, show);

	MSG msg;
	while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
		if (IsDialogMessageW(window, &msg)) continue;
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}
	return 0;
}
