# CppMarkdown
Markdown viewer/editor win32 app using C++ 
- Project made with Claude
- Download and run in Windows 11 > https://github.com/RoshLew/CppMarkdown/releases/download/Markdown/CppMark.exe

## Features
- WYSIWYG editing: type straight into the finished page, with real tables, pictures and tick boxes, and no Markdown marks in sight. The file stays plain Markdown, and only what you edit is changed in it
- Source editor that styles Markdown as you type, with an optional side-by-side preview. **Ctrl+E** switches between this and WYSIWYG
- CommonMark plus tables, task lists, footnotes, alerts, highlights, maths (shown as source text) and `[TOC]`
- Tabs, file and outline sidebars, find and replace, focus mode
- Opens Word documents (`.docx`) as Markdown, with their pictures; the Word file itself is never changed
- Export to PDF (needs Microsoft Edge), HTML and plain text
- Built-in and custom themes: **Themes > Open Themes Folder**

## WYSIWYG keys
- **Enter** starts a new paragraph, list item or table row; on an empty item it ends the list. **Shift+Enter** breaks the line
- **Ctrl+Enter** carries on below a table or code block
- **Tab** and **Shift+Tab** nest list items and move between table cells; Tab in the last cell adds a row
- Right-click in a table to add or delete rows and columns
- **Ctrl+click** follows a link; **Ctrl+K** in a link changes its address
- Markdown typed by hand works too: `# `, `- `, `1. `, `> `, `**bold**`, ```` ``` ````

## Build
Needs Windows 10 or later and either Visual Studio with the C++ workload (C++20), or [MSYS2](https://www.msys2.org) with the UCRT64 GCC toolchain (`pacman -S mingw-w64-ucrt-x86_64-toolchain`). `build.cmd` uses Visual Studio if it finds it, otherwise GCC.

- `build.cmd` makes the Release build, `bin\Release\CppMark.exe`
- `build.cmd Debug` makes the Debug build
- `build.cmd test` makes the Release build and runs all tests

The tests briefly open the app's window. Settings are kept in `%APPDATA%\CppMark\settings.ini`.
