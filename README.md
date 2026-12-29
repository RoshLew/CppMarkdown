# CppMarkdown
Markdown viewer/editor win32 app using C++ 
- Project made with Claude

## Features
- Live editor that styles Markdown as you type, with an optional side-by-side preview
- CommonMark plus tables, task lists, footnotes, alerts, highlights, maths (shown as source text) and `[TOC]`
- Tabs, file and outline sidebars, find and replace, focus mode
- Opens Word documents (`.docx`) as Markdown, with their pictures; the Word file itself is never changed
- Export to PDF (needs Microsoft Edge), HTML and plain text
- Built-in and custom themes: **Themes > Open Themes Folder**

## Build
Needs Windows 10 or later and Visual Studio with the C++ workload (C++20).

- `build.cmd` makes the Release build, `bin\Release\CppMark.exe`
- `build.cmd Debug` makes the Debug build
- `build.cmd test` makes the Release build and runs all tests

The tests briefly open the app's window. Settings are kept in `%APPDATA%\CppMark\settings.ini`.
