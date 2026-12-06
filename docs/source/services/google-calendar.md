Google Calendar
===============

The Google Calendar plugin shows calendars as feeds and events as articles. You can read cached events offline, create and edit events on writable calendars, and receive local reminders.

The plugin is available starting with RSS Guard 5.3.1.

## Connect Your Account

RSS Guard uses OAuth to read your calendar list and to read and edit events. Google Calendar and Gmail use separate authorizations.

1. In RSS Guard, open **Accounts → Add account** and select **Google Calendar**.
2. Enter an **Account name** and your Google OAuth **Client ID** and **Client secret**. If your build includes preconfigured Calendar credentials, you can leave both OAuth fields blank. See the steps below to create your own credentials.
3. Select **Test setup**, sign in to Google in your browser and grant Calendar access.
4. Return to RSS Guard and save the account when the dialog shows **Tested successfully**.

If you need to sign in again later, choose **Authorize Google Calendar** from the account menu.

### Create Your Own OAuth Client

1. Create or select a project in Google Cloud and enable the **Google Calendar API**.
2. Configure the OAuth consent screen in **Google Auth platform**. If your app is **External** and in **Testing**, add the Google account you will connect under **Audience → Test users**.
3. For an external app, add the scopes `https://www.googleapis.com/auth/calendar.calendarlist.readonly` and `https://www.googleapis.com/auth/calendar.events` under **Data Access**.
4. Under **Clients**, create a **Desktop app** OAuth client and copy its client ID and secret into RSS Guard. RSS Guard chooses a local browser callback port automatically.

Google expires refresh tokens for external projects in **Testing** after seven days when Calendar access is requested. See Google's [Calendar API quickstart](https://developers.google.com/workspace/calendar/api/quickstart/nodejs), [OAuth consent setup](https://developers.google.com/workspace/guides/configure-oauth-consent) and [token expiration rules](https://developers.google.com/identity/protocols/oauth2#expiration).

## Fetch and View Events

RSS Guard discovers your calendars when you first save the account. To download or refresh events, select a calendar and choose **Feeds → Fetch selected**. Events can also update automatically through the usual feed settings.

Use **Refresh calendar list** after adding a calendar or changing calendar access in Google Calendar. Enable **Refresh calendar list on startup** if you want RSS Guard to do this each time it starts.

In **Calendar setup**, **Keep past events** and **Fetch future events** set a rolling cache window. The defaults are 30 days back and 365 days ahead. Recurring events appear as individual occurrences. To view event details, select an event or choose **Event details** from its context menu. The preview offers **Open in Google Calendar** and **Join meeting** when the event provides those links.

Calendars shared with read-only access support viewing events. Calendars shared with free/busy access require additional permissions to show event details.

## Create and Edit Events

Choose **New event** from the account or calendar menu. Select a writable calendar and enter the event details. For existing events, choose **Edit event** in the preview or context menu. The editor supports timed and all-day events, time zones, and daily, weekly, monthly or yearly recurrence. When editing a recurring event, choose **This occurrence** or **The whole series**. Custom recurrence rules are kept until you replace them.

If an event already has attendees, you can choose to notify them about changes. Use Google Calendar to cancel events or manage calendars, sharing and attendee lists. Deleting an event article in RSS Guard only removes it locally.

## Set Up Local Reminders

In the account's **Reminders** tab, turn on **Enable local reminders**. Enter comma-separated **Local offsets** in minutes before the event starts, such as `30, 0` for 30 minutes before and at the start. You can set **Repeat every** to repeat local reminders until the event ends. For all-day events, local offsets count back from **All-day time** on the first day in the calendar's time zone.

Select **Use Google's popup reminder offsets** to use the event's popup reminders or the calendar defaults. This requires at least 28 days in **Fetch future events**. For custom offsets, the future cache window must cover the longest offset. To override the account rules for one calendar, edit that calendar and open its **Reminders** tab.

RSS Guard checks cached events every 30 minutes by default while it is running. At each check it can deliver reminders that became due during the preceding interval. Reminders apply to both read and unread events.

RSS Guard delivers reminders under **Miscellaneous events** in its [notification settings](../features/notifications).
