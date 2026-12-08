ft_vox for Windows
==================

Requirements: a 64-bit Windows PC whose graphics card and drivers support OpenGL 4.6.

Run
---
Double-click ft_vox.exe.

Keep this folder together
-------------------------
ft_vox.exe loads its files from the "shaders" and "textures" folders next to it.
Do not move ft_vox.exe out of this folder, or the game will not start.
To launch it from somewhere else (Desktop, taskbar), right-click ft_vox.exe,
choose "Create shortcut", and move the shortcut instead.

If nothing opens
----------------
Run ft_voxDebug.exe instead. It is the same game with a console window that
shows error messages, so if the game fails to start, the console tells you why
(for example, a graphics card that does not support OpenGL 4.6).
ft_voxDebug.exe also writes everything it prints to console.log and error.log
in this folder. Each launch replaces the previous logs. Send them when you
report a problem.

Custom world seed: choose it in Singleplayer, or skip the menu from a
command prompt in this folder with
    ft_vox.exe 1234

Server (work in progress)
-------------------------
ft_vox_server.exe is the multiplayer server, still in progress. For now it only
checks that this PC generates the same world as Linux. From a command prompt in
this folder, run
    ft_vox_server.exe --gen-hash 42
The last line it prints must be 474ab5bc0d94902b.
