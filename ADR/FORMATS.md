# Матрица форматов

Что каждый формат сохраняет из модели (ADR-0004) при экспорте. При открытии читается то же самое, плюс упрощения из ADR-0009. ✔ полностью, ◐ частично (пояснение), ✖ теряется (экспорт предупреждает).

## Содержимое
| Возможность | DOCX | ODT | RTF | PDF | HTML | MD | TXT | .scroll |
|---|---|---|---|---|---|---|---|---|
| Текст, абзацы | ✔ | ✔ | ✔ | ✔ | ✔ | ✔ | ✔ | ✔ |
| Жирный, курсив | ✔ | ✔ | ✔ | ✔ | ✔ | ✔ | ✖ | ✔ |
| Подчёркнутый | ✔ | ✔ | ✔ | ✔ | ✔ | ✖ | ✖ | ✔ |
| Зачёркнутый | ✔ | ✔ | ✔ | ✔ | ✔ | ✔ (GFM) | ✖ | ✔ |
| Шрифт, размер | ✔ | ✔ | ✔ | ✔ | ✔ | ✖ | ✖ | ✔ |
| Цвет текста, маркер | ✔ | ✔ | ✔ | ✔ | ✔ | ✖ | ✖ | ✔ |
| Индексы | ✔ | ✔ | ✔ | ✔ | ✔ | ◐ `<sup>` | ✖ | ✔ |
| Ссылки | ✔ | ✔ | ✔ | ✔ | ✔ | ✔ | ◐ адрес в скобках | ✔ |
| Стили и заголовки | ✔ | ✔ | ✔ | ✔ вид + закладки | ✔ | ✔ `#` | ✖ | ✔ |
| Выравнивание, отступы, интервалы | ✔ | ✔ | ✔ | ✔ | ✔ | ✖ | ✖ | ✔ |
| Позиции табуляции | ✔ | ✔ | ✔ | ✔ | ◐ таб как пробелы | ✖ | ◐ символ таба | ✔ |
| Списки | ✔ | ✔ | ✔ | ✔ | ✔ | ✔ | ◐ маркер текстом | ✔ |
| Разделитель | ✔ граница абзаца | ✔ | ✔ | ✔ | ✔ `<hr>` | ✔ `---` | ◐ строка дефисов | ✔ |
| Разрыв страницы | ✔ | ✔ | ✔ | ✔ | ◐ CSS при печати | ✖ | ✖ | ✔ |
| Таблицы | ✔ | ✔ | ✔ | ✔ | ✔ | ◐ без объединений и рамок | ◐ ячейки через таб | ✔ |
| Линии ячеек (толщина, вид, цвет, без рамок) и черта над и под абзацем (ADR-0028) | ✔ tblBorders, tcBorders, pBdr | ✔ fo:border | ✔ clbrdr, brdrt, brdrb | ✔ вектором | ✔ CSS border | ✖ | ✖ | ✔ |
| Картинки в тексте | ✔ | ✔ | ✔ | ✔ | ✔ data: | ◐ папка рядом | ✖ | ✔ |
| Факсимиле, плавающие картинки | ◐ по номерам страниц возможен сдвиг (ADR-0012) | ✔ | ✔ | ✔ | ◐ на месте якоря | ✖ | ✖ | ✔ с правилами |
| Разделы и ориентация листов | ✔ | ✔ | ✔ | ✔ | ◐ @page | ✖ | ✖ | ✔ |
| Колонтитулы, номера страниц | ✔ | ✔ | ✔ | ✔ | ✖ | ✖ | ✖ | ✔ |
| Поля «страница X из Y» в колонтитуле, его выравнивание (ADR-0027) | ✔ поля PAGE, NUMPAGES | ✔ page-number, page-count | ✔ поля | ✔ числами | ✖ | ✖ | ✖ | ✔ |
| Не отрывать от следующего, не разрывать абзац, с новой страницы | ✔ | ✔ | ✔ | ✔ как разбито | ✖ | ✖ | ✖ | ✔ |
| Профиль (стили) | ✔ styles.xml | ✔ styles.xml | ✔ stylesheet | ✔ как отрисовано | ✔ CSS | ✖ | ✖ | ✔ ссылка + копия |
| Внедрённые шрифты | ✔ odttf | ✔ Fonts/ | ✖ | ✔ урезанные | ✖ | ✖ | ✖ | не нужно |

## Метаданные
| Поле Scrolls | DOCX | ODT | PDF (Info / XMP) | RTF | HTML | MD (front matter) |
|---|---|---|---|---|---|---|
| Название | dc:title | dc:title | /Title / dc:title | \title | `<title>` | title |
| Тема | dc:subject | dc:subject | /Subject / dc:description* | \subject | нет | subject |
| Автор | dc:creator | meta:initial-creator | /Author / dc:creator | \author | meta author | author |
| Ключевые слова | cp:keywords | meta:keyword | /Keywords / pdf:Keywords | \keywords | meta keywords | keywords |
| Описание | dc:description | dc:description | свой ключ / dc:description | \doccomm | meta description | description |
| Категория | cp:category | user-defined | свой ключ | \category | нет | category |
| Состояние | cp:contentStatus | user-defined | свой ключ | нет | нет | status |
| Язык | dc:language | dc:language | /Lang в Catalog / dc:language | \deflang | `<html lang>` | lang |
| Компания | app:Company | user-defined | свой ключ / pdfx | \company | нет | company |
| Руководитель | app:Manager | user-defined | свой ключ / pdfx | \manager | нет | manager |
| Владелец | custom Owner | user-defined Owner | /Owner / pdfx:Owner | \company (если совпадает) | нет | owner |
| Кем сохранён | cp:lastModifiedBy | dc:creator | нет / xmp | \operator | нет | нет |
| Номер редакции | cp:revision | meta:editing-cycles | нет | \version | нет | нет |
| Версия | cp:version | user-defined | свой ключ | \vern | нет | version |
| Время правки | app:TotalTime | meta:editing-duration | нет | \edmins | нет | нет |
| Шаблон | app:Template | meta:template | нет | нет | нет | нет |
| Создан | dcterms:created | meta:creation-date | /CreationDate / xmp:CreateDate | \creatim | dcterms.created | date |
| Изменён | dcterms:modified | dc:date | /ModDate / xmp:ModifyDate, xmp:MetadataDate | \revtim | dcterms.modified | modified |
| Напечатан | cp:lastPrinted | meta:print-date | нет | \printim | нет | нет |
| Приложение | app:Application, AppVersion | meta:generator | /Creator / xmp:CreatorTool | нет | meta generator | нет |
| PDF Producer | нет | нет | /Producer / pdf:Producer | нет | нет | нет |
| Идентификатор | dc:identifier | dc:identifier* | /ID / xmpMM:DocumentID | нет | нет | id |
| Статистика | app: Pages, Words, Characters… | meta:document-statistic | нет | \nofpages \nofwords \nofchars | нет | нет |
| Свои свойства | custom.xml | meta:user-defined | свои ключи Info / pdfx: | \userprops | meta name | ключи |
| Даты файла NTFS | все форматы: SetFileTime после записи | | | | | |
`*` dc:description в XMP общий для темы и описания: при экспорте в PDF тема пишется в /Subject, описание в XMP dc:description и свой ключ Info `/Description`.
TXT внутри метаданных не имеет, только даты файла.

## Кодировки TXT
| | Открыть | Сохранить |
|---|---|---|
| UTF-8 (с BOM и без) | ✔ | ✔ (без BOM по умолчанию) |
| UTF-16 LE/BE с BOM | ✔ | ✔ LE |
| Windows-1251 | ✔ определение | ✔ |
| KOI8-R, CP866 | ✔ определение | ✖ |
| Windows-1252 | ✔ определение | ✖ |
