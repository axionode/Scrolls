# Scrolls

Портативный офлайн-редактор документов для Windows 10/11. Открывает DOCX, DOC, ODT, RTF, Markdown, TXT, HTML и PDF, чистит документы до текста или без потери оформления, экспортирует с полным контролем метаданных и дат, хранит шаблоны с группами и тегами, ставит факсимиле на страницы, восстанавливает работу после сбоя. Стек и философия Finpulse и Zenithar: C++20, чистый Win32, Direct2D/DirectWrite, один exe, без сети.

Все решения и план: [ADR/README.md](ADR/README.md). Вопросы владельцу: [ADR/QUESTIONS.md](ADR/QUESTIONS.md).

## Состояние
Этап 2, веха **M0 (фундамент)**: окно со своим заголовком, строка меню, стартовый экран (новый, открыть, из шаблона, недавние файлы), язык интерфейса EN/RU, папка `Scrolls Data` и база `scrolls.db`, одна копия приложения с передачей файлов от повторного запуска и перетаскиванием, сторонние библиотеки и словари, 48 подготовленных шрифтов. Редактор документов появится в вехе M1 (ADR/FEATURES.md).

## Сборка
Linux (кросс-компиляция, так собирается выпускной exe):
```
sudo apt install g++-mingw-w64-x86-64-posix cmake ninja-build python3
./build.sh            # dist/Scrolls.exe + проверка, что в exe нет сетевых DLL
./build.sh tests      # тесты переносимого ядра на Linux
```
Windows (MSVC): `build.cmd` из "Developer Command Prompt for VS 2022" или с установленными Build Tools.

Запуск: `dist\Scrolls.exe`. Рядом создаётся `Scrolls Data` (настройки, библиотека, сессия). Удаление: exe и папка.

## Структура
```
ADR/          решения, вопросы, вехи, схемы, форматы, каркасы экранов
src/app       окно, меню, стартовый экран, диалоги
src/ui        тулкит Direct2D (из Zenithar)
src/core      переносимое ядро: текст, JSON, даты, строки EN/RU
src/storage   SQLite
src/services  папка данных, scrolls.db, недавние файлы
assets/fonts  12 семейств × 4 начертания (tools/fonts/build_fonts.py), лицензии OFL
assets/dict   словари Hunspell ru_RU и en_US с лицензиями
third_party   sqlite3mc, miniz, pugixml, md4c, hunspell, hyphen-en (LICENSE и VERSION у каждого)
tests         свой раннер, тесты ядра и библиотек
tools         check_imports, gen_strings.py, fetch_third_party.sh, fonts/build_fonts.py
```

## Для ИИ-агента
- Сначала прочитай `ADR/README.md`, затем ADR по теме задачи. Решения в статусе "Принято" не переписываются, изменения новым ADR.
- Строки интерфейса только через `src/core/strings.txt` (id|English|Russian), затем `python3 tools/gen_strings.py`. Строка без перевода не собирается.
- В `src/core` (и будущих `src/doc`, `src/formats`, `src/pdf`) нельзя подключать `windows.h`: этот код собирается и тестируется на Linux (`./build.sh tests`).
- Исключения и RTTI выключены в нашем коде, ошибки через `Status`/`Result<T>`. Hunspell собирается отдельной библиотекой со своими флагами.
- Никакого сетевого кода (ADR-0019). `build.sh` проверяет таблицу импорта exe.
- Сторонний код и словари обновляются только скриптом `tools/fetch_third_party.sh`, шрифты скриптом `tools/fonts/build_fonts.py` (Python + fontTools).
- В тексте документации и интерфейса не используются длинные тире.
