// For license of this file, see <project-root-folder>/LICENSE.md.

#ifndef SETTINGSKEYS_H
#define SETTINGSKEYS_H

#include "definitions/definitions.h"

#include <QDateTime>
#include <QList>
#include <QNetworkProxy>
#include <QString>
#include <QVariant>

#define KEY  RSSGUARD_DLLSPEC extern const QString
#define DKEY const QString

#define VALUE(x)           RSSGUARD_DLLSPEC extern const x
#define NON_CONST_VALUE(x) extern x

#define DVALUE(x)           const x
#define NON_CONST_DVALUE(x) x

#define SETTING(x)       x, x ## Def
#define DEFAULT_VALUE(x) x ## Def
#define GROUP(x)         x::ID

namespace DialogGeometries {
  KEY ID;
}

namespace FileDialogPaths {
  KEY ID;
}

namespace Cookies {
  KEY ID;
}

namespace Web {
  KEY ID;

  KEY FollowLinks;
  VALUE(bool) FollowLinksDef;

#if defined(WEB_ARTICLE_VIEWER_WEBENGINE)
  KEY WebEngineChromiumFlags;
  VALUE(QString) WebEngineChromiumFlagsDef;
#endif
} // namespace Web

namespace WebEngineAttributes {
  KEY ID;
}

namespace MessageBoxDontShows {
  KEY ID;
}

namespace VideoPlayer {
  KEY ID;

  KEY MpvUseCustomConfigFolder;
  VALUE(bool) MpvUseCustomConfigFolderDef;

  KEY MpvCustomConfigFolder;
  VALUE(QString) MpvCustomConfigFolderDef;
} // namespace VideoPlayer

// Feeds.
namespace Feeds {
  KEY ID;

  KEY UpdateTimeout;
  VALUE(int) UpdateTimeoutDef;

  KEY CountFormat;
  VALUE(char*) CountFormatDef;

  KEY CountAlignment;
  VALUE(Qt::AlignmentFlag) CountAlignmentDef;

  KEY KeepCursorInCenter;
  VALUE(bool) KeepCursorInCenterDef;

  KEY EnableTooltipsFeedsMessages;
  VALUE(bool) EnableTooltipsFeedsMessagesDef;

  KEY StrikethroughDisabledFeeds;
  VALUE(bool) StrikethroughDisabledFeedsDef;

  KEY DontAskWhenMarkinAllRead;
  VALUE(bool) DontAskWhenMarkinAllReadDef;

  KEY FetchOnlyWhenNotGameMode;
  VALUE(bool) FetchOnlyWhenNotGameModeDef;

  KEY FetchOnlyWhenNetworkConnected;
  VALUE(bool) FetchOnlyWhenNetworkConnectedDef;

  KEY PauseFeedFetching;
  VALUE(bool) PauseFeedFetchingDef;

  KEY AutoUpdateInterval;
  VALUE(int) AutoUpdateIntervalDef;

  KEY PropagateFeedListStates;
  VALUE(bool) PropagateFeedListStatesDef;

  KEY AutoUpdateEnabled;
  VALUE(bool) AutoUpdateEnabledDef;

  KEY FastAutoUpdate;
  VALUE(bool) FastAutoUpdateDef;

  KEY AutoUpdateOnlyUnfocused;
  VALUE(bool) AutoUpdateOnlyUnfocusedDef;

  KEY FeedsUpdateOnStartup;
  VALUE(bool) FeedsUpdateOnStartupDef;

  KEY FeedsUpdateStartupDelay;
  VALUE(double) FeedsUpdateStartupDelayDef;

  KEY SortAlphabetically;
  VALUE(bool) SortAlphabeticallyDef;

  KEY ShowTreeBranches;
  VALUE(bool) ShowTreeBranchesDef;

  KEY HideCountsIfNoUnread;
  VALUE(bool) HideCountsIfNoUnreadDef;

  KEY AlwaysShowCountsLabelsImportant;
  VALUE(bool) AlwaysShowCountsLabelsImportantDef;

  KEY UpdateFeedListDuringFetching;
  VALUE(bool) UpdateFeedListDuringFetchingDef;

  KEY AutoExpandOnSelection;
  VALUE(bool) AutoExpandOnSelectionDef;

  KEY RestoreLastSelectedItem;
  VALUE(bool) RestoreLastSelectedItemDef;

  KEY LastSelectedItem;
  VALUE(QString) LastSelectedItemDef;

  KEY OnlyBasicShortcutsInLists;
  VALUE(bool) OnlyBasicShortcutsInListsDef;

  KEY CustomizeListFont;
  VALUE(bool) CustomizeListFontDef;

  KEY ListFont;
  KEY ListFontUnread;
} // namespace Feeds

// Messages.
namespace Messages {
  KEY ID;

  KEY LimitArticleImagesHeight;
  VALUE(int) LimitArticleImagesHeightDef;

  KEY LimitEnclosureImagesHeight;
  VALUE(int) LimitEnclosureImagesHeightDef;

  KEY DisplayEnclosuresInMessage;
  VALUE(bool) DisplayEnclosuresInMessageDef;

  KEY AvoidOldArticles;
  VALUE(bool) AvoidOldArticlesDef;

  KEY CopyArticlePattern;
  VALUE(QString) CopyArticlePatternDef;

  KEY CopyArticleEscapeCsv;
  VALUE(bool) CopyArticleEscapeCsvDef;

  KEY FontAa;
  VALUE(bool) FontAaDef;

  KEY ShapeAa;
  VALUE(bool) ShapeAaDef;

  KEY ArticleListLazyLoading;
  VALUE(bool) ArticleListLazyLoadingDef;

  KEY ArticleListColumnProfiles;
  VALUE(bool) ArticleListColumnProfilesDef;

  KEY ArticleMarkOnSelection;
  VALUE(int) ArticleMarkOnSelectionDef;

  KEY ArticleMarkOnSelectionDelay;
  VALUE(int) ArticleMarkOnSelectionDelayDef;

  KEY DateTimeToAvoidArticle;
  VALUE(QDateTime) DateTimeToAvoidArticleDef;

  KEY HoursToAvoidArticle;
  VALUE(int) HoursToAvoidArticleDef;

  KEY LimitDoNotRemoveUnread;
  VALUE(bool) LimitDoNotRemoveUnreadDef;

  KEY LimitDoNotRemoveStarred;
  VALUE(bool) LimitDoNotRemoveStarredDef;

  KEY LimitRecycleInsteadOfPurging;
  VALUE(bool) LimitRecycleInsteadOfPurgingDef;

  KEY LimitCountOfArticles;
  VALUE(int) LimitCountOfArticlesDef;

  KEY AlwaysDisplayItemPreview;
  VALUE(bool) AlwaysDisplayItemPreviewDef;

  KEY EnableMessagePreview;
  VALUE(bool) EnableMessagePreviewDef;

  KEY ShowResourcesInArticles;
  VALUE(bool) ShowResourcesInArticlesDef;

  KEY Zoom;
  VALUE(qreal) ZoomDef;

  KEY FixupFutureArticleDateTimes;
  VALUE(bool) FixupFutureArticleDateTimesDef;

  KEY UseCustomDate;
  VALUE(bool) UseCustomDateDef;

  KEY CustomDateFormat;
  VALUE(char*) CustomDateFormatDef;

  KEY UseCustomTime;
  VALUE(bool) UseCustomTimeDef;

  KEY CustomFormatForDatesOnly;
  VALUE(char*) CustomFormatForDatesOnlyDef;

  KEY UseCustomFormatForDatesOnly;
  VALUE(bool) UseCustomFormatForDatesOnlyDef;

  KEY RelativeTimeForNewerArticles;
  VALUE(int) RelativeTimeForNewerArticlesDef;

  KEY ArticleListPadding;
  VALUE(int) ArticleListPaddingDef;

  KEY ShowFeedIconInFeedColumn;
  VALUE(bool) ShowFeedIconInFeedColumnDef;

  KEY MultilineArticleList;
  VALUE(bool) MultilineArticleListDef;

  KEY SwitchArticleListRtl;
  VALUE(bool) SwitchArticleListRtlDef;

  KEY CustomTimeFormat;
  VALUE(QString) CustomTimeFormatDef;

  KEY ClearReadOnExit;
  VALUE(bool) ClearReadOnExitDef;

  KEY IgnoreContentsChanges;
  VALUE(bool) IgnoreContentsChangesDef;

  KEY MarkUnreadOnUpdated;
  VALUE(bool) MarkUnreadOnUpdatedDef;

  KEY MarkReadAfterOpenedExtInt;
  VALUE(bool) MarkReadAfterOpenedExtIntDef;

  KEY UnreadIconType;
  VALUE(int) UnreadIconTypeDef;

  KEY BringAppToFrontAfterMessageOpenedExternally;
  VALUE(bool) BringAppToFrontAfterMessageOpenedExternallyDef;

  KEY KeepCursorInCenter;
  VALUE(bool) KeepCursorInCenterDef;

  KEY ShowOnlyUnreadMessages;
  VALUE(bool) ShowOnlyUnreadMessagesDef;

  KEY PreviewerFontStandard;
  NON_CONST_VALUE(QString) PreviewerFontStandardDef;

  KEY CustomizeListFont;
  VALUE(bool) CustomizeListFontDef;

  KEY ListFont;
  KEY ListFontUnread;
} // namespace Messages

// Custom skin colors.
namespace CustomSkinColors {
  KEY ID;

  KEY Enabled;
  VALUE(bool) EnabledDef;

  KEY CustomSkinColors;
} // namespace CustomSkinColors

// GUI.
namespace GUI {
  KEY ID;

  KEY SettingsSelectedSection;
  VALUE(QString) SettingsSelectedSectionDef;

  KEY EnableNotifications;
  VALUE(bool) EnableNotificationsDef;

  KEY UseToastNotifications;
  VALUE(bool) UseToastNotificationsDef;

  KEY ToastNotificationsPosition;
  VALUE(int) ToastNotificationsPositionDef;

  KEY ToastNotificationsDuration;
  VALUE(int) ToastNotificationsDurationDef;

  KEY ToastNotificationsScreen;
  VALUE(int) ToastNotificationsScreenDef;

  KEY ToastNotificationsHorizontalMargin;
  VALUE(int) ToastNotificationsHorizontalMarginDef;

  KEY ToastNotificationsVerticalMargin;
  VALUE(int) ToastNotificationsVerticalMarginDef;

  KEY ToastNotificationsOpacity;
  VALUE(double) ToastNotificationsOpacityDef;

  KEY ToastNotificationsWidth;
  VALUE(int) ToastNotificationsWidthDef;

  KEY FeedViewState;
  VALUE(QString) FeedViewStateDef;

  KEY MessageViewState;
  VALUE(QString) MessageViewStateDef;

  KEY MessageViewStateFeed;
  VALUE(QString) MessageViewStateFeedDef;

  KEY MessageViewStateCategory;
  VALUE(QString) MessageViewStateCategoryDef;

  KEY MessageViewStateAccount;
  VALUE(QString) MessageViewStateAccountDef;

  KEY MessageViewStateLabels;
  VALUE(QString) MessageViewStateLabelsDef;

  KEY MessageViewStateLabel;
  VALUE(QString) MessageViewStateLabelDef;

  KEY MessageViewStateProbes;
  VALUE(QString) MessageViewStateProbesDef;

  KEY MessageViewStateProbe;
  VALUE(QString) MessageViewStateProbeDef;

  KEY MessageViewStateImportant;
  VALUE(QString) MessageViewStateImportantDef;

  KEY MessageViewStateUnread;
  VALUE(QString) MessageViewStateUnreadDef;

  KEY MessageViewStateBin;
  VALUE(QString) MessageViewStateBinDef;

  KEY SplitterFeeds;
  VALUE(QList<QVariant>) SplitterFeedsDef;

  KEY SplitterMessagesIsVertical;
  VALUE(bool) SplitterMessagesIsVerticalDef;

  KEY SplitterMessagesVertical;
  VALUE(QList<QVariant>) SplitterMessagesVerticalDef;

  KEY SplitterMessagesHorizontal;
  VALUE(QList<QVariant>) SplitterMessagesHorizontalDef;

  KEY ToolbarIconSize;
  VALUE(int) ToolbarIconSizeDef;

  KEY ToolbarStyle;
  VALUE(Qt::ToolButtonStyle) ToolbarStyleDef;

  KEY FeedsToolbarActions;
  VALUE(char*) FeedsToolbarActionsDef;

  KEY FeedsFilterMatchMode;
  VALUE(int) FeedsFilterMatchModeDef;

  KEY StatusbarActions;
  VALUE(char*) StatusbarActionsDef;

  KEY MainWindowInitialSize;
  KEY MainWindowInitialPosition;

  KEY IsMainWindowMaximizedBeforeFullscreen;
  VALUE(bool) IsMainWindowMaximizedBeforeFullscreenDef;

  KEY MainWindowStartsFullscreen;
  VALUE(bool) MainWindowStartsFullscreenDef;

  KEY MainWindowStartsHidden;
  VALUE(bool) MainWindowStartsHiddenDef;

  KEY DimBlockedWindows;
  VALUE(bool) DimBlockedWindowsDef;
  KEY DimmingColor;
  VALUE(QString) DimmingColorDef;
  KEY DimmingOpacity;
  VALUE(int) DimmingOpacityDef;
  KEY DimmingFadeDuration;
  VALUE(int) DimmingFadeDurationDef;
  KEY CommandPaletteOpacity;
  VALUE(int) CommandPaletteOpacityDef;
  KEY CommandPalettePins;

  KEY MainWindowStartsMaximized;
  VALUE(bool) MainWindowStartsMaximizedDef;

  KEY MainMenuVisible;
  VALUE(bool) MainMenuVisibleDef;

  KEY ToolbarsVisible;
  VALUE(bool) ToolbarsVisibleDef;

  KEY ListHeadersVisible;
  VALUE(bool) ListHeadersVisibleDef;

  KEY MessageViewerToolbarsVisible;
  VALUE(bool) MessageViewerToolbarsVisibleDef;

  KEY StatusBarVisible;
  VALUE(bool) StatusBarVisibleDef;

  KEY FeedListVisible;
  VALUE(bool) FeedListVisibleDef;

  KEY HideMainWindowWhenMinimized;
  VALUE(bool) HideMainWindowWhenMinimizedDef;

  KEY ForcedSkinColors;
  VALUE(bool) ForcedSkinColorsDef;

  KEY AlternateRowColorsInLists;
  VALUE(bool) AlternateRowColorsInListsDef;

  KEY UseTrayIcon;
  VALUE(bool) UseTrayIconDef;

  KEY MonochromeTrayIcon;
  VALUE(bool) MonochromeTrayIconDef;

  KEY CustomColoredTrayIcon;
  VALUE(bool) CustomColoredTrayIconDef;

  KEY CustomColoredTrayIconBackground;
  VALUE(char*) CustomColoredTrayIconBackgroundDef;

  KEY CustomColoredTrayIconText;
  VALUE(char*) CustomColoredTrayIconTextDef;

  KEY CustomColoredTrayIconAsAppIcon;
  VALUE(bool) CustomColoredTrayIconAsAppIconDef;

  KEY CustomizeAppFont;
  VALUE(bool) CustomizeAppFontDef;

  KEY AppFont;

  KEY FontAntialiasing;
  VALUE(bool) FontAntialiasingDef;

  KEY ColoredBusyTrayIcon;
  VALUE(bool) ColoredBusyTrayIconDef;

  KEY UnreadNumbersInTrayIcon;
  VALUE(bool) UnreadNumbersInTrayIconDef;

#if (defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)) || defined(Q_OS_WIN)
  KEY UnreadNumbersOnTaskBar;
  VALUE(bool) UnreadNumbersOnTaskBarDef;
#endif

#if defined(Q_OS_WIN)
  KEY TaskbarThumbnailButtons;
  VALUE(bool) TaskbarThumbnailButtonsDef;

  KEY TaskbarErrorProgress;
  VALUE(bool) TaskbarErrorProgressDef;
#endif

  KEY UnreadNumbersOnWindow;
  VALUE(bool) UnreadNumbersOnWindowDef;

  KEY TabCloseMiddleClick;
  VALUE(bool) TabCloseMiddleClickDef;

  KEY TabCloseDoubleClick;
  VALUE(bool) TabCloseDoubleClickDef;

  KEY TabNewDoubleClick;
  VALUE(bool) TabNewDoubleClickDef;

  KEY HideTabBarIfOnlyOneTab;
  VALUE(bool) HideTabBarIfOnlyOneTabDef;

  KEY MessagesToolbarDefaultButtons;
  VALUE(char*) MessagesToolbarDefaultButtonsDef;

  KEY MessagesFilterMatchMode;
  VALUE(int) MessagesFilterMatchModeDef;

  KEY DefaultSortColumnFeeds;
  VALUE(int) DefaultSortColumnFeedsDef;

  KEY HeightRowMessages;
  VALUE(int) HeightRowMessagesDef;

  KEY HeightRowFeeds;
  VALUE(int) HeightRowFeedsDef;

  KEY DefaultSortOrderFeeds;
  VALUE(Qt::SortOrder) DefaultSortOrderFeedsDef;

  KEY IconTheme;

  KEY Skin;

  KEY Style;
  VALUE(char*) StyleDef;
} // namespace GUI

// Network.
namespace Network {
  KEY ID;

  KEY SendDNT;
  VALUE(bool) SendDNTDef;

  KEY EnableHttp2;
  VALUE(bool) EnableHttp2Def;

  KEY CustomUserAgent;
  VALUE(QString) CustomUserAgentDef;

  KEY IgnoreAllCookies;
  VALUE(bool) IgnoreAllCookiesDef;
} // namespace Network

// General.
namespace General {
  KEY ID;

  KEY DisableDebugOutput;
  VALUE(bool) DisableDebugOutputDef;

  KEY UpdateOnStartup;
  VALUE(bool) UpdateOnStartupDef;

  KEY ShowSplashScreen;
  VALUE(bool) ShowSplashScreenDef;

  KEY FirstRun;
  VALUE(bool) FirstRunDef;

  KEY Language;
  VALUE(QString) LanguageDef;
} // namespace General

// Proxy.
namespace Proxy {
  KEY ID;
  KEY Type;

  VALUE(QNetworkProxy::ProxyType) TypeDef;

  KEY Host;
  VALUE(QString) HostDef;

  KEY Username;
  VALUE(QString) UsernameDef;

  KEY Password;
  VALUE(QString) PasswordDef;

  KEY Port;
  VALUE(int) PortDef;
} // namespace Proxy

// Database.
namespace Database {
  KEY ID;

  KEY CleanupTiming;
  KEY CleanupRemoveReadMessages;
  KEY CleanupShrinkDatabase;
  KEY CleanupRemoveOldMessages;
  KEY CleanupRemoveRecycleBin;
  KEY CleanupRemoveStarredMessages;
  KEY CleanupOlderThanDays;

  KEY MySQLHostname;
  VALUE(QString) MySQLHostnameDef;

  KEY MySQLUsername;
  VALUE(QString) MySQLUsernameDef;

  KEY MySQLPassword;
  VALUE(QString) MySQLPasswordDef;

  KEY MySQLPort;
  VALUE(int) MySQLPortDef;

  KEY MySQLDatabase;
  VALUE(char*) MySQLDatabaseDef;

  KEY ActiveDriver;
  VALUE(char*) ActiveDriverDef;
} // namespace Database

// Keyboard.
namespace Keyboard {
  KEY ID;
}

// Notifications.
namespace Notifications {
  KEY ID;
}

// External tools.
namespace ExternalTools {
  KEY ID;
}

// Web browser.
namespace Browser {
  KEY ID;

  KEY LoadExternalResources;
  VALUE(bool) LoadExternalResourcesDef;

  KEY CustomExternalBrowserEnabled;
  VALUE(bool) CustomExternalBrowserEnabledDef;

  KEY CustomExternalBrowserExecutable;
  VALUE(QString) CustomExternalBrowserExecutableDef;

  KEY CustomExternalBrowserArguments;
  VALUE(char*) CustomExternalBrowserArgumentsDef;

  KEY CustomExternalEmailEnabled;
  VALUE(bool) CustomExternalEmailEnabledDef;

  KEY CustomExternalEmailExecutable;
  VALUE(QString) CustomExternalEmailExecutableDef;

  KEY CustomExternalEmailArguments;
  VALUE(char*) CustomExternalEmailArgumentsDef;
} // namespace Browser

// Categories.
namespace CategoriesExpandStates {
  KEY ID;
}

#endif // SETTINGSKEYS_H
