// For license of this file, see <project-root-folder>/LICENSE.md.

#ifndef DEFINITIONS_H
#define DEFINITIONS_H

#include <QDebug>
#include <QtGlobal>

#define RSSGUARD_PLUGIN_API_VERSION 6

#if QT_VERSION < 0x060700 // Qt < 6.7.0
#define STATE_CHANGED stateChanged
#else
#define STATE_CHANGED checkStateChanged
#endif

#define SERVICE_CODE_STD_RSS   "std-rss"
#define SERVICE_CODE_TT_RSS    "tt-rss"
#define SERVICE_CODE_NEXTCLOUD "nextcloud"
#define SERVICE_CODE_GREADER   "greader"
#define SERVICE_CODE_FEEDLY    "feedly"
#define SERVICE_CODE_INOREADER "inoreader"
#define SERVICE_CODE_GMAIL     "gmail"
#define SERVICE_CODE_XMPP      "xmpp"

#define OAUTH_DECRYPTION_KEY 11451167756100761335ul
#define OAUTH_REDIRECT_URI   "http://localhost"

#define ENCLOSURES_OUTER_SEPARATOR '#'
#define ECNLOSURES_INNER_SEPARATOR '&'

#define URI_SCHEME_FEED_SHORT "feed:"
#define URI_SCHEME_FEED       "feed://"

#define URI_SCHEME_HTTP_SHORT "http:"
#define URI_SCHEME_HTTP       "http://"

#define URI_SCHEME_HTTPS_SHORT "https:"
#define URI_SCHEME_HTTPS       "https://"

#define DEFAULT_LOCALE "en_US"

#define NO_PARENT_CATEGORY -1
#define ID_RECYCLE_BIN     -2
#define ID_IMPORTANT       -3
#define ID_LABELS          -4
#define ID_UNREAD          -5
#define ID_PROBES          -6

#define MSG_SCORE_MAX 100.0
#define MSG_SCORE_MIN 0.0

#define LOWER_TITLE_ROLE            64
#define HIGHLIGHTED_FOREGROUND_ROLE 65
#define HIGHLIGHTED_BACKGROUND_ROLE 66
#define TEXT_DIRECTION_ROLE         67

#define SOUNDS_BUILTIN_DIRECTORY    ":/sounds"
#define ARGUMENTS_LIST_SEPARATOR    "\n"
#define DEFAULT_SQL_MESSAGES_FILTER "0 > 1"
#define MAX_MULTICOLUMN_SORT_STATES 3

#if QT_VERSION >= 0x050F00 // Qt >= 5.15.0
#define SPLIT_BEHAVIOR Qt::SplitBehaviorFlags
#else
#define SPLIT_BEHAVIOR QString::SplitBehavior
#endif

#define RELEASES_LIST "https://api.github.com/repos/martinrotter/rssguard/releases"
#define URL_REGEXP                                     \
        "^(http|https|feed|ftp):\\/\\/"                      \
        "[\\w\\-_]+(\\.[\\w\\-_]+)+([\\w\\-\\.,@?^=%&amp;:/" \
        "~\\+#]*[\\w\\-\\@?^=%&amp;/"                        \
        "~\\+#])?$"
#define SCRIPT_SOURCE_TYPE_REGEXP    "^.+#.*$"
#define TEXT_TITLE_LIMIT             30
#define TEXT_TOOLTIP_LIMIT           50
#define RESELECT_MESSAGE_THRESSHOLD  500
#define ICON_SIZE_SETTINGS           16
#define MSG_DATETIME_DIFF_THRESSHOLD 1000 * 120 // In seconds.
#define CLOSE_LOCK_TIMEOUT           500
#define DOWNLOAD_TIMEOUT             30000
#define MESSAGES_VIEW_DEFAULT_COL    100
#define MESSAGES_VIEW_MINIMUM_COL    16
#define FEEDS_VIEW_COLUMN_COUNT      3
#define DEFAULT_DAYS_TO_DELETE_MSG   14
#define ELLIPSIS_LENGTH              3
#define DEFAULT_AUTO_UPDATE_INTERVAL 900  // In seconds.
#define AUTO_UPDATE_INTERVAL         10   // In seconds.
#define STARTUP_UPDATE_DELAY         15.0 // In seconds.
#define CHANGE_EVENT_DELAY           250
#define FLAG_ICON_SUBFOLDER          "flags"
#define SEARCH_BOX_ACTION_NAME       "search"
#define HIGHLIGHTER_ACTION_NAME      "highlighter"
#define FILTER_ACTION_NAME           "filter"
#define SPACER_ACTION_NAME           "spacer"
#define SEPARATOR_ACTION_NAME        "separator"
#define FILTER_RIGHT_MARGIN          5
#define FEEDS_VIEW_INDENTATION       10
#define MIME_TYPE_ITEM_POINTER       "rssguard/itempointer"
#define ENCRYPTION_FILE_NAME         "key.private"
#define RELOAD_MODEL_BORDER_NUM      20
#define DEFAULT_NOTIFICATION_VOLUME  50
#define MAX_THREADPOOL_THREADS       32
#define WEB_BROWSER_SCROLL_STEP      50.0
#define MAX_NUMBER_OF_REDIRECTIONS   4

#define NOTIFICATIONS_MARGIN    16
#define NOTIFICATIONS_WIDTH     350
#define NOTIFICATIONS_TIMEOUT   15
#define NOTIFICATIONS_PAGE_SIZE 10

#define EXTERNAL_TOOL_SEPARATOR "|||"

#define USER_DATA_PLACEHOLDER  "%data%"
#define SKIN_STYLE_PLACEHOLDER "%style%"

#define CLI_VER_SHORT "v"
#define CLI_VER_LONG  "version"

#define CLI_HELP_SHORT "h"
#define CLI_HELP_LONG  "help"

#define CLI_DAT_SHORT "d"
#define CLI_DAT_LONG  "data"

#define CLI_LOG_SHORT "l"
#define CLI_LOG_LONG  "log"

#define CLI_SIN_SHORT "s"
#define CLI_SIN_LONG  "no-single-instance"

#define CLI_FORCETEXT_LONG "force-text-browser"

#define CLI_USERAGENT_SHORT "u"
#define CLI_USERAGENT_LONG  "user-agent"

#define CLI_STYLE_SHORT "t"
#define CLI_STYLE_LONG  "style"

#define CLI_DEBUG_SHORT "g"
#define CLI_DEBUG_LONG  "debug"

#define CLI_QUIT_INSTANCE "q"
#define CLI_IS_RUNNING    "a"

#define CLI_THREADS "threads"

#define CLI_MEMORY_DIAGNOSTICS "memory-diagnostics"

#define HTTP_CODE_NOT_MODIFIED      304
#define HTTP_CODE_TOO_MANY_REQUESTS 429
#define HTTP_CODE_UNAVAILABLE       503

#define HTTP_HEADERS_ACCEPT          "Accept"
#define HTTP_HEADERS_CONTENT_TYPE    "Content-Type"
#define HTTP_HEADERS_ACCEPT_LANGUAGE "Accept-Language"
#define HTTP_HEADERS_CONTENT_LENGTH  "Content-Length"
#define HTTP_HEADERS_AUTHORIZATION   "Authorization"
#define HTTP_HEADERS_USER_AGENT      "User-Agent"
#define HTTP_HEADERS_COOKIE          "Cookie"

#define LOGSEC_NETWORK        "network: "
#define LOGSEC_FEEDMODEL      "feed-model: "
#define LOGSEC_FEEDDOWNLOADER "feed-downloader: "
#define LOGSEC_ARTICLEFILTER  "article-filtering: "
#define LOGSEC_HTMLVIEWER     "html-viewer: "
#define LOGSEC_MESSAGEMODEL   "message-model: "
#define LOGSEC_JS             "javascript: "
#define LOGSEC_GUI            "gui: "
#define LOGSEC_MPV            "libmpv: "
#define LOGSEC_QTMULTIMEDIA   "qtmultimedia: "
#define LOGSEC_NOTIFICATIONS  "notifications: "
#define LOGSEC_CORE           "core: "
#define LOGSEC_DB             "database: "
#define LOGSEC_NEXTCLOUD      "nextcloud: "
#define LOGSEC_GREADER        "greader: "
#define LOGSEC_FEEDLY         "feedly: "
#define LOGSEC_TTRSS          "tt-rss: "
#define LOGSEC_GMAIL          "gmail: "
#define LOGSEC_OAUTH          "oauth: "
#define LOGSEC_XMPP           "xmpp: "
#define LOGSEC_MEMORY         "memory-diagnostics: "

#define MAX_ZOOM_FACTOR     5.0f
#define MIN_ZOOM_FACTOR     0.25f
#define DEFAULT_ZOOM_FACTOR 1.0f
#define ZOOM_FACTOR_STEP    0.015f

#define HTTP_COMPLETE_USERAGENT                                  \
        QByteArrayLiteral("Mozilla/5.0 (Windows NT 10.0; Win64; x64) " \
                          "AppleWebKit/537.36 (KHTML, like Gecko) "    \
                          "Chrome/150.0.0.0 "                          \
                          "Safari/537.36")

#define FEED_REGEX_MATCHER          \
        "<link[^>]+type=\"application\\/" \
        "(?:atom\\+xml|rss\\+xml|feed\\+json|json)\"[^>]*>"
#define FEED_HREF_REGEX_MATCHER "href=\"([^\"]+)\""

#define PLACEHOLDER_UNREAD_COUNTS "%unread"
#define PLACEHOLDER_ALL_COUNTS    "%all"

#define BACKUP_NAME_SETTINGS   "config"
#define BACKUP_SUFFIX_SETTINGS ".ini.backup5"
#define BACKUP_NAME_DATABASE   "database"
#define BACKUP_SUFFIX_DATABASE ".db.backup5"

#define APP_DB_MYSQL_DRIVER "QMYSQL"
#define APP_DB_MYSQL_TEST   "MySQLTest"
#define APP_DB_MYSQL_PORT   3306

#define APP_DB_SQLITE_DRIVER "QSQLITE"
#define APP_DB_SQLITE_PATH   "database"
#define APP_DB_SQLITE_FILE   "database.db"

// Keep this in sync with schema versions declared in SQL initialization code.
#define APP_DB_SCHEMA_VERSION                "107"
#define APP_DB_SCHEMA_FIRST_VERSION          "100"
#define APP_DB_INIT_FILE_PATTERN             "db_init.sql"
#define APP_DB_UPDATE_FILE_PATTERN           "db_update_%1_%2.sql"
#define APP_DB_COMMENT_SPLIT                 "-- !\r?\n"
#define APP_DB_NAME_PLACEHOLDER              "##"
#define APP_DB_AUTO_INC_PRIM_KEY_PLACEHOLDER "$$"
#define APP_DB_BLOB_PLACEHOLDER              "^^"
#define APP_DB_TEXT_PLACEHOLDER              "**"
#define APP_DB_COLLATE_PLACEHOLDER           "~~"
#define APP_DB_FKEYS_ENABLE_PLACEHOLDER      "§§1"
#define APP_DB_FKEYS_DISABLE_PLACEHOLDER     "§§0"

#define APP_CFG_PATH "config"
#define APP_CFG_FILE "config.ini"

#define APP_SKIN_USER_FOLDER   "skins"
#define APP_SKIN_DEFAULT       "minimal-light"
#define APP_SKIN_DEFAULT_DARK  "minimal-dark"
#define APP_SKIN_METADATA_FILE "metadata.xml"

#if defined(FORCE_BUNDLE_ICONS)
// Forcibly bundle icons.
#define APP_ICON_THEME_DEFAULT      "Breeze"
#define APP_ICON_THEME_DARK_DEFAULT "Breeze Dark"
#elif defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
// Do not force default icon theme on Linux.
#define APP_ICON_THEME_DEFAULT      ""
#define APP_ICON_THEME_DARK_DEFAULT ""
#else
// Use some default theme otherwise.
#define APP_ICON_THEME_DEFAULT      "Breeze"
#define APP_ICON_THEME_DARK_DEFAULT "Breeze Dark"
#endif

#define APP_LOCAL_ICON_THEME_FOLDER "icons"
#define APP_NO_THEME                ""

// Use OS default style everywhere.
#define APP_STYLE_DEFAULT "Fusion"

// Column indexes for the model.
#define MSG_MDL_ID_INDEX          0
#define MSG_MDL_READ_INDEX        1
#define MSG_MDL_IMPORTANT_INDEX   2
#define MSG_MDL_DELETED_INDEX     3
#define MSG_MDL_PDELETED_INDEX    4
#define MSG_MDL_FEED_ID_INDEX     5
#define MSG_MDL_TITLE_INDEX       6
#define MSG_MDL_URL_INDEX         7
#define MSG_MDL_AUTHOR_INDEX      8
#define MSG_MDL_DCREATED_INDEX    9
#define MSG_MDL_DRETRIEVED_INDEX  10
#define MSG_MDL_CONTENTS_INDEX    11
#define MSG_MDL_SCORE_INDEX       12
#define MSG_MDL_ACCOUNT_ID_INDEX  13
#define MSG_MDL_CUSTOM_ID_INDEX   14
#define MSG_MDL_CUSTOM_DATA_INDEX 15
#define MSG_MDL_FEED_TITLE_INDEX  16
#define MSG_MDL_HAS_ENCLOSURES    17
#define MSG_MDL_LABELS            18
#define MSG_MDL_CONTENTS_KIND     19

// Indexes of columns as they are DEFINED IN THE TABLE for MESSAGES.
#define MSG_DB_ID_INDEX          0
#define MSG_DB_READ_INDEX        1
#define MSG_DB_IMPORTANT_INDEX   2
#define MSG_DB_DELETED_INDEX     3
#define MSG_DB_PDELETED_INDEX    4
#define MSG_DB_FEED_ID_INDEX     5
#define MSG_DB_TITLE_INDEX       6
#define MSG_DB_URL_INDEX         7
#define MSG_DB_AUTHOR_INDEX      8
#define MSG_DB_DCREATED_INDEX    9
#define MSG_DB_DRETRIEVED_INDEX  10
#define MSG_DB_CONTENTS_INDEX    11
#define MSG_DB_ENCLOSURES_INDEX  12
#define MSG_DB_SCORE_INDEX       13
#define MSG_DB_ACCOUNT_ID_INDEX  14
#define MSG_DB_CUSTOM_ID_INDEX   15
#define MSG_DB_CUSTOM_DATA_INDEX 16
#define MSG_DB_LABELS_IDS        17
#define MSG_DB_CONTENTS_KIND_INDEX 18
#define MSG_DB_JSON_DATA_INDEX     19

// Indexes of columns as they are DEFINED IN THE TABLE for CATEGORIES.
#define CAT_DB_ID_INDEX          0
#define CAT_DB_ORDER_INDEX       1
#define CAT_DB_PARENT_ID_INDEX   2
#define CAT_DB_TITLE_INDEX       3
#define CAT_DB_DESCRIPTION_INDEX 4
#define CAT_DB_DCREATED_INDEX    5
#define CAT_DB_ICON_INDEX        6
#define CAT_DB_ACCOUNT_ID_INDEX  7
#define CAT_DB_CUSTOM_ID_INDEX   8
#define CAT_DB_CUSTOM_DATA_INDEX 9

// Indexes of columns as they are DEFINED IN THE TABLE for FEEDS.
#define FDS_DB_ID_INDEX                        0
#define FDS_DB_ORDER_INDEX                     1
#define FDS_DB_TITLE_INDEX                     2
#define FDS_DB_DESCRIPTION_INDEX               3
#define FDS_DB_DCREATED_INDEX                  4
#define FDS_DB_ICON_INDEX                      5
#define FDS_DB_CATEGORY_INDEX                  6
#define FDS_DB_SOURCE_INDEX                    7
#define FDS_DB_UPDATE_TYPE_INDEX               8
#define FDS_DB_UPDATE_INTERVAL_INDEX           9
#define FDS_DB_IS_OFF_INDEX                    10
#define FDS_DB_IS_QUIET_INDEX                  11
#define FDS_DB_IS_RTL_INDEX                    12
#define FDS_DB_ADD_ANY_DATETIME_ARTICLES_INDEX 13
#define FDS_DB_DATETIME_TO_AVOID_INDEX         14
#define FDS_DB_KEEP_CUSTOMIZE                  15
#define FDS_DB_KEEP_ARTICLES_COUNT             16
#define FDS_DB_KEEP_UNREAD_ARTICLES            17
#define FDS_DB_KEEP_STARRED_ARTICLES           18
#define FDS_DB_RECYCLE_ARTICLES                19
#define FDS_DB_ACCOUNT_ID_INDEX                20
#define FDS_DB_CUSTOM_ID_INDEX                 21
#define FDS_DB_CUSTOM_DATA_INDEX               22
#define FDS_DB_OPEN_ARTICLES_INDEX             23
#define FDS_DB_EXCLUDE_GLOBAL_UNREAD_INDEX      24

// Indexes of columns for feed models.
#define FDS_MODEL_TITLE_INDEX  0
#define FDS_MODEL_ID_INDEX     1
#define FDS_MODEL_COUNTS_INDEX 2

#if defined(Q_OS_LINUX)
#define OS_ID "Linux"
#elif defined(Q_OS_FREEBSD)
#define OS_ID "FreeBSD"
#elif defined(Q_OS_NETBSD)
#define OS_ID "NetBSD"
#elif defined(Q_OS_OPENBSD)
#define OS_ID "OpenBSD"
#elif defined(Q_OS_OS2)
#define OS_ID "OS2"
#elif defined(Q_OS_MACOS)
#define OS_ID "macOS"
#elif defined(Q_OS_WIN)
#define OS_ID "Windows"
#elif defined(Q_OS_UNIX)
#define OS_ID "Unix"
#else
#define OS_ID ""
#endif

// Paths.
#define APP_THEME_PATH QSL(":/graphics")
#define APP_SQL_PATH   QSL(":/sql")
#define APP_INFO_PATH  QSL(":/text")

#define APP_ICON_SCALABLE_PATH QSL(":/graphics/rssguard.svg")
#define APP_ICON_PATH          QSL(":/graphics/rssguard.png")
#define APP_ICON_UNREAD_PATH   QSL(":/graphics/rssguard_plain.png")
#define APP_ICON_MUSTR_PATH       QSL(":/graphics/rssguard_mustr.png")
#define APP_ICON_MUSTR_UNREAD_PATH QSL(":/graphics/rssguard_plain_mustr.png")

#define APP_ICON_MONO_PATH        QSL(":/graphics/rssguard_mono.png")
#define APP_ICON_MONO_UNREAD_PATH QSL(":/graphics/rssguard_plain_mono.png")

#define APP_SKIN_PATH          QSL(":/skins")
#define APP_INITIAL_FEEDS_PATH QSL(":/initial_feeds")
#define APP_LANG_PATH          QSL(":/localization")

#if defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
#define APP_DESKTOP_ENTRY_FILE "rssguard.desktop.in"
#define APP_DESKTOP_ENTRY_PATH QSL(":/desktop")
#endif

//
// Source code specific enhancements.
//
#if QT_VERSION >= 0x050E00 // Qt >= 5.14.0
#define FROM_LIST_TO_SET(x, y) (x(y.begin(), y.end()))
#else
#define FROM_LIST_TO_SET(x, y) (x::fromList(y))
#endif

#ifndef qDebugNN
#define qDebugNN qDebug().noquote().nospace()
#endif

#ifndef qWarningNN
#define qWarningNN qWarning().noquote().nospace()
#endif

#ifndef qCriticalNN
#define qCriticalNN qCritical().noquote().nospace()
#endif

#ifndef qInfoNN
#define qInfoNN qInfo().noquote().nospace()
#endif

#define NONQUOTE_W_SPACE_DOT(x) " " << (x) << "."
#define NONQUOTE_W_SPACE(x)     " " << (x) << " "
#define QUOTE_W_SPACE_DOT(x)    " '" << (x) << "'."
#define QUOTE_W_SPACE_COMMA(x)  " '" << (x) << "',"
#define QUOTE_W_SPACE(x)        " '" << (x) << "' "
#define QUOTE_NO_SPACE(x)       "'" << (x) << "'"

#ifndef QSL
// Thin macro wrapper for literal strings.
// They are much more memory efficient and faster.
// Use it for all literals except for two cases:
//  a) Methods which take QLatin1String (use QLatin1String for literal argument
//  too), b) Construction of empty literals "", use QString() instead of
//  QStringLiteral("").
#define QSL(x) QStringLiteral(x)
#endif

#ifndef QL1S
// Macro for latin strings. Latin strings are
// faster than QStrings created from literals.
#define QL1S(x) QLatin1String(x)
#endif

#ifndef QL1C
// Macro for latin chars.
#define QL1C(x) QLatin1Char(x)
#endif

#endif // DEFINITIONS_H
