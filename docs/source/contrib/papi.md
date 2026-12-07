Plugin API
==========
A simple `C++` API allows you to create new service plugins. All base API classes can be found in the [`abstract`](https://github.com/martinrotter/rssguard/tree/master/src/librssguard/services/abstract) folder. The user must declare a subclass and implement all interface classes:

| Class                 | Purpose   |
| :---                  | ---       |
| `ServiceEntryPoint`   | The base class which provides basic information about the plugin name, author, etc. It also provides methods which are called when a new account is created or when existing accounts are loaded from the database. |
| `ServiceRoot`         | This is the core "account" class that represents an account node in the feed list and offers an interface for all critical plugin functionality, including handlers called on plugin start and stop, marking messages as read, unread, starred, or deleted, unassigning labels, and so on. |

The API is reasonably simple to understand, but relatively extensive. Sane defaults are used where it makes sense.

A plugin must be compiled as a separate library, which can then be loaded dynamically by RSS Guard. A good example of a plugin can be seen [here](https://github.com/martinrotter/rssguard/tree/devbuild5/src/librssguard-greader).

Service plugin metadata must include an integer `rssguardPluginApiVersion` matching
`RSSGUARD_PLUGIN_API_VERSION` in `definitions.h`. RSS Guard checks it before constructing a plugin.
Rebuild external plugins for version 6.

Version 6 replaces `contextMenuFeedsList()` and `contextMenuMessagesList()` with
`feedContextActions(selected_items, focused_item, action_owner)` and
`messageContextActions(selected_messages, action_owner)`. These hooks run on the
GUI thread. The focused feed-tree item is passed explicitly and may be null.
Parent temporary actions to `action_owner` and bind them to the supplied
selection when creating them. Actions with a fixed target can be borrowed from
their existing owner.

Services can override `ServiceRoot::modifyArticleOnOpen(Feed&, const Message&)` to return
a modified copy of a stored article when it is opened in the previewer. The default
returns `std::nullopt` to keep the article as is. The hook runs synchronously on the
GUI thread. Preserve the article's database ID, feed ID, account ID, and custom ID
in the returned copy. RSS Guard displays the returned article and passes it through
its normal article update path.

Use `Message::jsonData()` to read the account's per-article metadata as a
`QJsonObject`. `Message::setJsonData()` stages a whole-object replacement for the
next save. Pass an empty object to clear it. To change one field, read the current
object, edit the field, and pass the object back to the setter. `Message::m_customData`
is freeform text for user workflows such as article filters.

Version 4 added `Message::m_contentsKind` to record whether an article contains
original, adjusted, or fetched content. Use `Message::setFetchedContents()` to
set the body and its contents kind together after an extractor fetch.

Version 3 added `ServiceRoot::alwaysDetectsArticleContentChanges()`. Services can override it
to compare article contents even when **Ignore contents changes** is enabled.

In version 2, `TabContent::webBrowser()` started returning the active browser
or `nullptr`. Interactive scroll commands check visibility. Version 2 removes
`scrollableWebBrowser()` and the empty `WebViewer::reloadNetworkSettings()` hook and adds
opt-in PKCE support to `OAuth2Service`.
