# ZigRouter

Firmware that turns a Sonoff ZBBridge into a Zigbee router: it extends the range of the Zigbee network you already have, and shows on a web page of its own how it is connected. No case to open if the bridge runs Tasmota, and no cloud.

**<https://zigrouter.ctsite.cc/>** has the installer and a demo of that web page.

It is only a router. Your coordinator stays what it is; ZigRouter doesn't replace it.

ZigRouter is free and open source. To help me keep testing and maintaining it, you can [buy me a boba](https://tasict.bobaboba.me) by card without a PayPal account, or [tip with PayPal](https://paypal.me/tasict).

## Status

As of 0.7.0 it runs on two bridges, both installed over Tasmota and both updated from their own page since. One of them relayed for more than a day at a time, in a network of some 50 devices.

Used on real bridges: installing over Tasmota with its Wi-Fi network kept, installing over a cable, going back to Tasmota, joining and leaving a Zigbee network, reports to the coordinator, the Zigbee2MQTT converter and extension, the ping, the map, device names from a Tasmota coordinator, and updates from GitHub on both channels.

## Hardware

The Sonoff ZBBridge with an **ESP8266** and a Zigbee module with an EFR32MG21 (SM-011). The ZBBridge Pro (ZBBridge-P) has another chip and doesn't run this. [NamiBridge32](https://namibridge32.ctsite.cc/) supports that one, as a Zigbee bridge of its own; on a ZB-GW03 or SLZB-MR5U it can also be a repeater for the network you have.

The Zigbee module needs NCP firmware that speaks EZSP 14 or newer, signed for this module; its bootloader refuses anything else. `tools/efr32_xmodem.py <address> --ncp` fetches the image ZigRouter was tested with, [EmberZNet 9.1.2.0 by xsp1989](https://github.com/xsp1989/zigbeeFirmware), checks it and installs it through ZigRouter.

## What it does

- **Joining.** Permit joining on your coordinator and press the button: ZigRouter searches for 30 seconds and joins the first open network it finds.
- **Reports.** At an interval you set, the coordinator gets the uptime, the signal toward the next hop, the number of children and the firmware versions. [Zigbee2MQTT](#zigbee2mqtt) shows them.
- **Ping.** Four requests to the next hop: how many were answered, how long they took, and the signal of the last answer.
- **A map of the network**, drawn in three dimensions when you ask for it, with the signal of every link.
- **Device names.** From a Tasmota coordinator, on request, so the map says "Living Room" and not `0x4F2A`.
- **A Wi-Fi path to the bridge.** One more way between ZigRouter and a bridge of the same Zigbee network, for what can't get through over Zigbee: commands to the devices near ZigRouter, and what those devices report. The bridge has to support it: [the protocol](docs/wifi-link.md). It is new in 0.8.0: on a real network, bridges have switched to it by themselves only a few times so far.
- **One name for everything.** The hostname set on the page is the name on Wi-Fi, of the hotspot, in the browser and in Zigbee2MQTT.
- **A serial bridge** to the Zigbee module over TCP, for tools of your own.
- **The web page** is in English, 繁體中文 and 日本語, and is served from the bridge.

Zigbee transmit power is always the module's maximum.

## Installing

**If the bridge is your Zigbee coordinator now, don't install this on it:** its network is gone afterwards, and every device has to be paired again elsewhere.

A first image that doesn't start means opening the case and writing the flash over serial. The [installer](https://zigrouter.ctsite.cc/install/) goes through it step by step, over Tasmota or over a cable. From Tasmota it comes down to this:

1. Open the bridge's page, then Firmware Upgrade.
2. Under "Upgrade by file upload", choose `zigrouter-<version>.bin.gz` from the [latest release](https://github.com/ctsite/ZigRouter/releases/latest) and press Start upgrade.
3. Wait a minute with the power on, then open the same address. ZigRouter answering there is what tells that it worked; Tasmota's "Successful" alone doesn't.

If it can't join your Wi-Fi network, it opens the hotspot `ZigRouter-XXXX`, which leads to its setup page.

The first start takes over Tasmota's Wi-Fi network and removes its files, lists of Zigbee devices included. Tasmota's settings stay in the flash for the way back, until Erase All Settings. When Tasmota has run on the bridge again in between, ZigRouter takes its network anew and keeps its own other settings.

## Updates

The bridge asks GitHub once a day for a new version. A green dot on the Settings tab says there is one, on every page; nothing is installed until you press the button there. **Channel** there chooses what it is offered: Stable has releases only, Beta also the versions before them, `x.y.z-beta.n`, which have been tested less.

A file can be uploaded there, too. **Official Versions Only**, on from the start, takes only files signed with this project's key. Turn it off for a build of your own, or to go back to Tasmota with its `.bin.gz`.

There is no password: whoever is on your home network can open the page. Requests from other websites are refused.

## Zigbee2MQTT

[`zigbee2mqtt/zigrouter.mjs`](zigbee2mqtt/zigrouter.mjs) is an external converter that shows the reports, and [`zigbee2mqtt/zigrouter-rename.mjs`](zigbee2mqtt/zigrouter-rename.mjs) an external extension that makes the name there follow the hostname. The top of each file says where to put it.

## Building

With [PlatformIO](https://platformio.org) and Python 3:

```sh
pio run
```

The images are written to `~/esp/build/zigrouter/build/release/`, as `.bin` and `.bin.gz`; `workspace_dir` in `platformio.ini` changes the folder. They are unsigned, so a bridge that has ZigRouter takes them only with Official Versions Only off. With Node.js the web page inside is made smaller; without it, it is only larger.

| | |
|---|---|
| `test/host/run.sh` | The router's logic against a made-up Zigbee module, on this computer. Needs OpenSSL, Node.js and one earlier `pio run` |
| `python3 tools/mock_server.py` | The web page with a made-up bridge, at <http://127.0.0.1:8099/>; `node test/web/page.mjs` tries in Chrome how it tells of a new version |
| `python3 tools/mock_tasmota.py` | A made-up Tasmota coordinator, for the device names |
| `python3 tools/build_site.py --no-installer --serve` | The [website](site) with its demo, at <http://localhost:8035/>; `node test/web/site.mjs DIR` tries it in Chrome |
| `python3 tools/release.py` | A signed candidate, for whoever has the key |
| `python3 tools/sign.py --check FILE` | Whether a file is official, unsigned or signed by somebody else |

### Releasing

1. Set `version.txt`, `0.7.0` or `0.7.0-beta.1`, and write `i18n/notes/<version>.json`, a few short bullets in every language. Commit and push.
2. Tag that commit with the version and push the tag. [`release.yml`](.github/workflows/release.yml) tests, builds, signs and publishes it: the files as a GitHub release, and the image with the lists bridges read (`update.json`, `beta.json`) on the branch `updates`.
3. [`pages.yml`](.github/workflows/pages.yml) then builds the website with the newest release in its installer.

The website counts visits with Google Analytics, but only after a visitor allows it and only on its own address; the installer and the router's page have none. What is counted is on its privacy page, so a new event goes there in the same change.

Bridges read the branch through GitHub's API and not the release or the website, because those come from servers that don't agree to TLS records small enough for an ESP8266. A published version is never replaced; a mistake gets the next number. A fork needs its own key (`tools/sign.py`, the secret `ZR_SIGNING_KEY_RSA3072`) and its own addresses in `src/zr_ota.cpp` and `tools/release.py`.

## Licence

GPL-3.0-or-later, see [LICENSE](LICENSE). What others made and the firmware or the installer contains is in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

ZigRouter isn't connected with Sonoff, ITead or Tasmota.
