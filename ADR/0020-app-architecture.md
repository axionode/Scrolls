# ADR-0020: Архитектура приложения: слои, потоки, структура репозитория

- Статус: Принято (ответы владельца 2026-11-30)
- Дата: 2026-11-30
- Связано с: Zenithar ADR-0017; Scrolls ADR-0001, ADR-0004, ADR-0005, ADR-0009, ADR-0016, ADR-0017, ADR-0022

## Решение

### Слои (зависимости только сверху вниз)
```
src/app/        main.cpp (окно, цикл сообщений, одна копия, аргументы), App (вкладки, сессия),
                экраны: start (стартовый), editor (редактор документа), pdf (режим PDF),
                templates (библиотека), settings, help;
                диалоги: export (+метаданные), cleanup, lists, facsimile (добавление и обработка),
                save_template, page_setup, paragraph, find
src/editor/     DocView: layout (DirectWrite, кеш раскладок), paginate (страницы), render
                (IDWriteTextRenderer: экран, PDF, печать), caret, selection, input (клавиши,
                мышь, IME), floats (ручки объектов), spellview, invisibles
src/ui/         тулкит из Zenithar + tabs, toolbar, fontpicker, colorpicker, datetime, statusbar
src/services/   Session (открытые документы, вкладки, поток записи, горячий журнал),
                Recovery, Library (шаблоны, группы, теги, факсимиле, наборы метаданных и очистки,
                профили), ImportService, ExportService (атомарная запись, даты файла),
                ShellIntegration (реестр, ярлыки), Spell (Hunspell), Printing, PdfView
                (Windows.Data.Pdf), Settings, i18n, Log
src/storage/    sqlite (обёртка), library_db, session_db (схемы, миграции)
src/formats/    без Windows: docx, odt, rtf, html, md, txt (определение кодировки через интерфейс
                перекодировщика), doc (OLE), scroll, metadata (общие чтение и запись свойств),
                zip (обёртка miniz), xml (обёртка pugixml)
src/pdf/        без Windows: writer, ttf_subset, parser (xref, объекты, потоки), rewriter
src/doc/        без Windows: model, ops (операции и обратные), undo, serialize (двоичный для
                журнала, JSON для .scroll), cleanup, lists, find, stats (слова, знаки),
                numbering (номера списков), invariants, profile (разрешение стилей)
src/core/       без Windows: base (Result, uuid), text (UTF-8/16), unicode (классы символов,
                границы слов, алфавиты, двойники), date, json
```
`src/doc`, `src/formats`, `src/pdf`, `src/core` не включают `windows.h` и собираются в тестах на Linux. Перекодировка и WIC доступны им через узкие интерфейсы, которые реализует `services`.

### Документ во время работы
`OpenDocument` = модель + стек отмены + кеш раскладки + состояние вида (курсор, прокрутка, масштаб) + ссылка на сессию. Все изменения идут одним путём: команда редактора → операции модели → (1) применить, (2) записать в стек отмены, (3) записать в горячий журнал, (4) отметить блоки грязными для раскладки, проверки орфографии и уровня 2 сессии. Обойти этот путь нельзя, поэтому отмена, восстановление и показ не могут разойтись.

### Потоки
| Поток | Работа |
|---|---|
| UI | ввод, модель, раскладка, отрисовка, проверка орфографии порциями в простое |
| Запись сессии | транзакции `session.db` (уровень 2 и версии, ADR-0017) |
| Рабочий (по требованию) | экспорт больших документов и PDF, импорт больших файлов, разбор PDF в режиме PDF; работает над неизменяемой копией модели, прогресс и отмена в интерфейсе |
Массовая раскладка при открытии сначала идёт порциями в UI-потоке; отдельный поток раскладки вводится, только если замеры (ADR-0022) покажут необходимость.

### Ошибки и журнал работы
`Result<T>` во всех слоях, исключений нет. `logs\scrolls.log` с ротацией, без текстов документов, имён файлов и метаданных (только коды, размеры, длительности).

### Запуск
Процесс → окно с фоном (до 50 мс) → `scrolls.db` → `session.db` → восстановление вкладок прошлого сеанса или стартовый экран (до 300 мс). Шрифты, словари и миниатюры шаблонов загружаются лениво. Распаковка словарей при первом запуске идёт в простое.

### Структура репозитория
```
Scrolls/
  ADR/                  решения, вопросы, этапы, схема, форматы, каркасы
  src/  app/ editor/ ui/ services/ storage/ formats/ pdf/ doc/ core/ resources/
  third_party/  sqlite3mc/ miniz/ pugixml/ md4c/ hunspell/   (LICENSE и VERSION у каждого)
  assets/  fonts/ (48 ttf, manifest, licenses)  dict/ (ru_RU, en_US, лицензии)
  tests/   doc/ cleanup/ lists/ formats/ (эталонные файлы) pdf/ journal/ storage/
  tools/   check_imports, gen_strings.py, fonts/build_fonts.py, gen_corpus (тестовые документы)
  cmake/  CMakeLists.txt  build.cmd  build.sh
  README.md             сборка, запуск, раздел для ИИ-агента
```

## Последствия
Структура продолжает Finpulse и Zenithar. Всё ядро продукта (модель, очистка, списки, форматы, PDF) живёт в слоях без Windows и полностью покрывается тестами.
