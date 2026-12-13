# Схемы данных (черновик)

## 1. Родной формат `.scroll`
ZIP (deflate):
```
mimetype            "application/x-scrolls" (первым, без сжатия, как в ODT)
document.json       модель документа
meta.json           DocMeta (отдельно, чтобы читать свойства без разбора документа)
media/<sha256>.png|.jpg
thumbnail.png       первая страница, 240 px (для шаблонов и проводника, этап 2)
```
`document.json` (версия формата `"v": 1`):
```json
{
  "v": 1,
  "id": "6f1c…",
  "profile": {"mode": "custom", "id": "nordic"},
  "fileProfile": { "...": "профиль, снятый с исходного файла, или null" },
  "firstSection": {"size": [11906, 16838], "orient": "portrait",
                   "margins": [1134, 1134, 1134, 1134], "hf": [709, 709],
                   "header": null, "footer": [ {"t": "p", "...": "…"} ],
                   "pageNumbers": {"pos": "bottom-center", "fmt": "n", "start": 1},
                   "firstDifferent": false},
  "charFormats": [ {}, {"b": 1}, {"font": "Jost", "sz": 220, "color": "#88C0D0"} ],
  "lists": { "1": {"levels": [ {"kind": "bullet", "char": "•", "indent": 360, "hang": 360} ]} },
  "body": [
    {"t": "p", "id": 101, "style": "H1", "text": "Договор аренды", "runs": [[14, 0]]},
    {"t": "p", "id": 102, "text": "Арендодатель: …", "runs": [[13, 1], [5, 0]],
     "pfmt": {"align": "justify", "first": 709}, "list": null,
     "inlines": [[7, {"img": "a3f…", "w": 1440, "h": 720}]]},
    {"t": "sep", "id": 103, "kind": "thin"},
    {"t": "section", "id": 104, "props": {"orient": "landscape", "...": "…"}},
    {"t": "table", "id": 105, "cols": [3000, 6000], "borders": "all",
     "rows": [ {"header": true, "cells": [ {"blocks": [ {"t": "p", "id": 106, "text": "Позиция"} ]} ]} ]},
    {"t": "pagebreak", "id": 107}
  ],
  "floats": [
    {"id": 1, "kind": "facsimile", "media": "c9d…", "anchor": {"page": {"rule": "all"}},
     "x": 7200, "y": 14400, "w": 2268, "h": 1134, "fromRight": false, "fromBottom": true, "layer": "front"}
  ]
}
```
Длины в твипах, размеры шрифта в 1/20 пт, цвета `#RRGGBB` или `"auto"`. Неизвестные поля при чтении игнорируются (совместимость вперёд), отсутствующие получают значения по умолчанию.

## 2. `scrolls.db` (библиотека и настройки)
```sql
CREATE TABLE schema_version (version INTEGER NOT NULL);

CREATE TABLE settings (key TEXT PRIMARY KEY, value TEXT NOT NULL);         -- JSON

CREATE TABLE profiles (
  id TEXT PRIMARY KEY, name TEXT NOT NULL, kind TEXT NOT NULL,              -- classic|custom
  data TEXT NOT NULL,                                                       -- JSON Profile
  sort INTEGER NOT NULL DEFAULT 0, builtin INTEGER NOT NULL DEFAULT 0,
  updated_at TEXT NOT NULL);

CREATE TABLE media (sha256 TEXT PRIMARY KEY, mime TEXT NOT NULL, bytes BLOB NOT NULL,
  width INTEGER, height INTEGER, refcount INTEGER NOT NULL DEFAULT 0);

CREATE TABLE template_groups (id TEXT PRIMARY KEY, name TEXT NOT NULL UNIQUE, sort INTEGER NOT NULL);
CREATE TABLE tags (id TEXT PRIMARY KEY, name TEXT NOT NULL UNIQUE, color INTEGER NOT NULL);

CREATE TABLE templates (
  id TEXT PRIMARY KEY, name TEXT NOT NULL, group_id TEXT REFERENCES template_groups(id) ON DELETE SET NULL,
  description TEXT, snapshot BLOB NOT NULL,                                 -- сжатый .scroll без media
  thumbnail BLOB, meta_preset TEXT,                                         -- JSON или NULL
  favorite INTEGER NOT NULL DEFAULT 0, use_count INTEGER NOT NULL DEFAULT 0,
  created_at TEXT NOT NULL, updated_at TEXT NOT NULL, last_used_at TEXT,
  UNIQUE (group_id, name));
CREATE TABLE template_media (template_id TEXT REFERENCES templates(id) ON DELETE CASCADE,
  sha256 TEXT REFERENCES media(sha256), PRIMARY KEY (template_id, sha256));
CREATE TABLE template_tags (template_id TEXT REFERENCES templates(id) ON DELETE CASCADE,
  tag_id TEXT REFERENCES tags(id) ON DELETE CASCADE, PRIMARY KEY (template_id, tag_id));

CREATE TABLE facsimiles (
  id TEXT PRIMARY KEY, name TEXT NOT NULL, sha256 TEXT NOT NULL REFERENCES media(sha256),
  source_sha256 TEXT,                                                       -- исходная картинка до обработки
  processing TEXT NOT NULL,                                                 -- JSON: порог, мягкость, цвет, обрезка
  default_w INTEGER NOT NULL, default_h INTEGER NOT NULL,                   -- твипы
  sort INTEGER NOT NULL, created_at TEXT NOT NULL);

CREATE TABLE meta_presets (id TEXT PRIMARY KEY, name TEXT NOT NULL UNIQUE, fields TEXT NOT NULL,
  is_default INTEGER NOT NULL DEFAULT 0);
CREATE TABLE cleanup_presets (id TEXT PRIMARY KEY, name TEXT NOT NULL UNIQUE, mode TEXT NOT NULL,
  rules TEXT NOT NULL, builtin INTEGER NOT NULL DEFAULT 0);

CREATE TABLE user_dictionary (word TEXT PRIMARY KEY, added_at TEXT NOT NULL);
CREATE TABLE recent_files (path TEXT PRIMARY KEY, format TEXT, opened_at TEXT NOT NULL, pinned INTEGER NOT NULL DEFAULT 0);
CREATE TABLE shell_registration (key TEXT PRIMARY KEY, value TEXT NOT NULL);   -- путь exe, список ключей
```

## 3. `session.db` (открытые документы, ADR-0017)
```sql
CREATE TABLE documents (
  doc_id TEXT PRIMARY KEY,
  tab_order INTEGER NOT NULL,
  title TEXT NOT NULL,
  source_path TEXT, source_format TEXT, source_encoding TEXT,
  header BLOB NOT NULL,              -- двоичный заголовок: meta, профиль, разделы, списки, charFormats, floats
  block_order BLOB NOT NULL,         -- массив blockId верхнего уровня
  applied_seq INTEGER NOT NULL,      -- номер последней операции, вошедшей в это состояние
  dirty_vs_file INTEGER NOT NULL,    -- есть изменения, не записанные в исходный файл
  view_state TEXT,                   -- курсор, прокрутка, масштаб (JSON)
  is_template INTEGER NOT NULL DEFAULT 0, template_id TEXT,
  opened_at TEXT NOT NULL, updated_at TEXT NOT NULL,
  closed_at TEXT);                   -- не NULL: "недавно закрытые", чистятся через 7 дней

CREATE TABLE blocks (
  doc_id TEXT NOT NULL REFERENCES documents(doc_id) ON DELETE CASCADE,
  block_id INTEGER NOT NULL,
  version INTEGER NOT NULL,
  data BLOB NOT NULL,                -- двоичная сериализация блока (таблица целиком с ячейками)
  PRIMARY KEY (doc_id, block_id));

CREATE TABLE doc_media (doc_id TEXT NOT NULL REFERENCES documents(doc_id) ON DELETE CASCADE,
  sha256 TEXT NOT NULL, mime TEXT NOT NULL, bytes BLOB NOT NULL, PRIMARY KEY (doc_id, sha256));

CREATE TABLE versions (
  id INTEGER PRIMARY KEY, doc_id TEXT NOT NULL, created_at TEXT NOT NULL,
  reason TEXT NOT NULL,              -- save | close | periodic | before_overwrite | restore
  words INTEGER, snapshot BLOB NOT NULL);
CREATE INDEX versions_doc ON versions(doc_id, created_at);

CREATE TABLE session_state (key TEXT PRIMARY KEY, value TEXT NOT NULL);  -- clean_shutdown, active_tab, …
```
Режим WAL, `synchronous=FULL`, запись только из потока записи сессии.

## 4. Горячий журнал `recovery\<docId>.hot`
Файл 4 МБ, отображён в память.
```
Заголовок (64 байта):
  magic "SCHJ", version u16, flags u16, doc_id [16], base_seq u64, write_off u32, crc u32, резерв
Записи подряд от смещения 64, по кругу:
  seq u64 | len u32 | crc32 u32 (seq+len+payload) | payload [len] | выравнивание до 8 байт
Payload = операция модели (ADR-0004) в двоичном виде:
  op u8 | поля операции (blockId u64, offset u32, длины, строки UTF-16 с длиной, индексы charFormats,
          для новых charFormats/списков/медиа сами определения)
```
Чтение при восстановлении: от `base_seq` по возрастанию `seq`, проверка CRC, остановка на первой битой или не возрастающей записи. После подтверждения уровня 2 `base_seq` переносится вперёд, место переиспользуется.

## 5. Буфер обмена `Scrolls.Fragment`
Тот же JSON, что `document.json`, только `body` фрагмента, используемые `charFormats`, `lists` и `media` (base64). Формат регистрируется `RegisterClipboardFormatW(L"Scrolls.Fragment")`.
