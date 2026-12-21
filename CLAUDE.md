# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

RSS Guard: C++17 Qt Widgets feed reader. Qt 6 default, Qt 5.15 supported. CMake; MSVC 2022 on Windows.

## Build
- Out-of-source builds under `build/` (gitignored). Leave `build/Desktop_Qt_6_11_0_MSVC2022_64bit-Debug` (Qt Creator, JOM, tests off) alone; use a new `build/<task>-check` instead.
- `cmake -S . -B build/<dir> -DCMAKE_BUILD_TYPE=Debug -DCMAKE_PREFIX_PATH=C:/Qt/6.11.0/msvc2022_64 -DENABLE_TESTING=ON` then `cmake --build build/<dir>`. MSVC needs a VS developer environment.
- Options are documented at the top of `CMakeLists.txt`. Key ones: `ENABLE_TESTING`, `BUILD_WITH_QT6`, `WEB_ARTICLE_VIEWER_WEBENGINE`, and `ENABLE_MEDIAPLAYER_LIBMPV`/`_QTMULTIMEDIA` (pick one).

## Test
- All tests: `ctest --test-dir build/<dir> --label-exclude benchmark --output-on-failure`. One executable: add `-R test_x`.
- One test function: ctest can't pass args, so run the exe directly as `test_x.exe <function>`, with `QT_QPA_PLATFORM=offscreen` and the `PATH` that `add_rssguard_test()` in `tests/CMakeLists.txt` sets.
- New QtTest files register via `add_rssguard_test()`. On Windows, a test that needs the standard plugin or libmpv must be added to the matching list in that function.
- `test_article_extractor` needs Go.

## Format
Use the `uncrustify` skill. Never use clang-format.

## Architecture
- `src/librssguard`: shared lib with almost all the code. Tests link to it. `src/rssguard` holds only `main.cpp`.
- `src/librssguard-*`: one Qt plugin per account type (standard RSS, feedly, gmail, gcalendar, greader, nextcloud, ttrss, xmpp). Loaded by `miscellaneous/pluginfactory`.
- Anything a plugin or test uses must be marked `RSSGUARD_DLLSPEC`; a missing export shows up as a link error there. Only headers containing it are installed.
- Plugins implement `services/abstract/serviceentrypoint.h`. If the plugin ABI changes, bump `RSSGUARD_PLUGIN_API_VERSION` (`definitions/definitions.h`) and every `plugin.json` `rssguardPluginApiVersion` together.
- Feed tree: `ServiceRoot` (one per account) → `RootItem` subclasses (`Category`, `Feed`, `Label`, `RecycleBin`, special nodes) in `services/abstract`, subclassed by plugins. Views: `core/feedsmodel`, `messagesmodel` (SQL in `messagesmodelsqllayer`), plus proxy models.
- `qApp` = `Application::instance()`. Most subsystems are reached through it: `feedReader()` (feeds model, `FeedDownloader`), `settings()`, database, plugins.
- `core/feeddownloader` fetches on worker threads and runs article filters (`filtering/`, user JavaScript in `QJSEngine`) before saving to the database.
- DB: SQLite or MariaDB behind `database/databasedriver`. SQL lives in `databasequeries`. A schema change needs:
  - a new `resources/sql/db_update_N_N+1.sql`
  - an entry for it in `resources/sql.qrc`
  - an updated `db_init.sql`
  - a bump of `APP_DB_SCHEMA_VERSION`
- Settings: declare keys in `miscellaneous/settingskeys.*` with the `KEY`/`VALUE`/`DVALUE` macros. Read them with `qApp->settings()->value(GROUP(X), SETTING(X::Key))`.
- `localization/*.ts` files are synced from Crowdin. Don't edit them by hand.

## CI
`.github/workflows/rssguard.yml` builds Linux, macOS and Windows with Qt 5 and 6, with and without WebEngine. If you touch `QT_VERSION` or feature `#if`s, keep the other configurations compiling.
