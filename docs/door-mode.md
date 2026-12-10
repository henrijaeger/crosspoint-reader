# Door mode (doorsign fork)

This fork adds a door mode: when the reader goes to sleep at the office during
working hours, it shows the owner's status (pushed by a status server) instead
of the normal sleep screen. Outside door mode the reader behaves like upstream
CrossPoint.

## Settings

Door mode stays off until the office network, the status server and the device
token are set. The settings are only in the web interface.

1. Join the office Wi-Fi network once on the device: **Settings → Connectivity
   → Wi-Fi Networks**. The password is stored with the other saved networks.
2. From the Home screen, select **File Transfer**, then **Join Network**. The
   screen shows the device address (for example `http://crosspoint.local`).
3. Open that address in a browser, go to **Settings**, and fill in the
   **Door Sign** section:

| Setting | Value |
|---|---|
| Office Wi-Fi Network | Name (SSID) of the office network from step 1. It must be a saved network. |
| Status Server (host:port) | Address of the status server, for example `192.168.1.50:8765`. Without a port, `8765` is used. |
| Device Token | Token the status server expects from the reader. After saving, the page only shows `(unchanged)`; **Clear** removes it. |
| Working Hours Start / End | Door mode is only entered between these hours, Monday to Friday (default 07:00 to 19:00). The start must be before the end, or door mode stays off. |
| Holder Orientation | `Portrait` or `Portrait 180°`, depending on how the reader sits in the holder. |

## When door mode runs

Door mode starts when the reader goes to sleep (power button or auto-sleep) and
all of these are true:

- The reader is an X4 (not an X3).
- The settings above are complete.
- The battery is at 20 % or more.
- No Wi-Fi screen (File Transfer, OPDS) is open.
- It is Monday to Friday within the working hours. If the clock may be wrong
  because the reader was switched off since its last time sync, this check is
  skipped and the status server decides instead.
- The office network is in range.

Otherwise the reader sleeps as usual.

## How door mode ends

- Hold the power button for one second: the reader returns to reading.
- The office network is gone for 2 minutes (the reader was taken away), or the
  battery drops below 20 %: the reader sleeps as usual.
- Outside working hours the status server puts the reader to sleep with the
  door screen still shown. It wakes every few hours to check with the status
  server and continues at the start of the next working day. Holding the
  power button wakes it for reading instead, as from normal sleep; a short tap
  lets it sleep on (unless **Short Power Button Press** is set to **Sleep**,
  then a click wakes it).

## Storage

The settings are stored in `/.crosspoint/door.json` on the SD card. Like the
other credential stores, the token is obfuscated with a key bound to this
device, and the file cannot be downloaded or changed through the web
interface. If the SD card is moved to another device, the token must be
entered again.

## Set the values from a script

The web interface uses `POST /api/settings`; the same request works from a
shell:

```sh
curl -X POST http://crosspoint.local/api/settings \
  -H 'Content-Type: application/json' \
  -d '{"doorOfficeSsid":"Office","doorServer":"192.168.1.50:8765","doorToken":"<token>","doorStartHour":7,"doorEndHour":19,"doorOrientation":0}'
```

`doorStartHour` and `doorEndHour` are hours from 0 to 23. `doorOrientation` is
0 for portrait and 1 for portrait rotated by 180°.
