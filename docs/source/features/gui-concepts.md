General GUI Concepts & Manipulating Accounts & Adding Feeds
===========================================================
* The feed list displays all your feeds and other items such as the recycle bin.
* The article list displays all your articles depending on what is selected in the feed list.
* The article preview displays details of the selected article or information about the selected item from the feed list if no article is selected.
* The same embedded viewer is also used for built-in web browsing. Depending on the package you installed, RSS Guard uses either the `web` viewer based on Qt WebEngine or the lighter `text` viewer based on QTextBrowser.
* The title bar of RSS Guard displays the number of unread articles in square brackets.
* There are two toolbars available: a separate toolbar for the feed list and another for the article list.

```{note}
Package names contain `web` or `text` to show which article/web viewer is included. The `web` viewer is more browser-like and feature-complete. The `text` viewer is lighter, but some browser actions and complex page rendering features are not available. See more [here](article-display).
```

----
When you start RSS Guard for the first time, the `Add account` dialog lets you choose a service. You can add more accounts later through `Accounts -> Add account`.

<img alt="alt-img" src="images/accounts.png">

Each "account" offers account-specific actions that are accessible in the relevant submenu.

<img alt="alt-img" src="images/account-menu.png">

Available actions and setup fields depend on the selected service. See [Supported Feed Readers](../supported-readers) for the available account types. To keep subscriptions directly in RSS Guard, start with [Standard RSS, Atom, JSON and other feeds](../services/standard).

## Feed list colors
Bold items have unread articles. The color of a feed shows the first state that applies, in this order:

| Color | When it applies |
|---|---|
| Disabled items | The feed is switched off. |
| Errored items | The last fetch failed, or the feed was empty while `Report feed as broken when it contains no articles` is on. |
| Items with new articles | Unread articles arrived since you last opened the feed. |
| Unread items | The feed has unread articles. |
| Default text color | None of the above. |

A feed has new articles when a fetch adds unread articles, or, for local feeds such as RSS/Atom, when an update makes a read article unread. That only happens with `Keep the stored read state during ordinary updates` off, or with filters that use `msg.overwrite = true`. Read state synchronized from an online service never counts as new.

The feed stops having new articles when:
* you select it, or the folder or account that contains it, in the feed list;
* you click it again while it is selected;
* it has no unread articles left, for example after `Mark all as read`;
* RSS Guard restarts.

A fetch never clears the state, even when it fails or brings nothing new. While a feed is being fetched, it shows no error color.

Folders and accounts show errors and new articles of the feeds they contain, then their own unread articles, in the same order. This requires `Propagate feed state to parent nodes` in `Settings -> Feeds & articles`, which is on by default.

Colors marked `(selected)` in `Settings -> User interface -> Custom skin colors` are used instead for the selected row. See [Custom skin colors](skins.md#custom-skin-colors).

## External tool icons

In **Tools → Settings → External apps & tools → External tools**, select a tool and click **Change icon…** next to **Edit tool path**. Choose **Choose image…** to assign a custom icon, or **Use automatic icon** to restore the icon detected from the executable. The list previews the result; **Apply** or **OK** saves it.

Custom icons appear in the article list's **Open with external tool** menu and in link menus in both article viewers. The image is stored in your settings, so moving or deleting the original image does not remove the icon. Changing a tool's executable keeps its custom icon until you select **Use automatic icon**. Existing tools keep automatic icons until you choose an override. See [Flatpak setup](../troubleshooting/flatpak#adding-external-tools) if you use the Flatpak package. This feature addresses [#2492](https://github.com/martinrotter/rssguard/issues/2492).
