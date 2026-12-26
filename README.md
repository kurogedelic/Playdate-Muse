# Playdate-Muse

![Playdate Muse](playdate-muse.jpg)

Muse Gadget on the Panic Playdate, with no relay machine.

The Playdate has Bluetooth hardware, but current firmware does not expose
it to apps. This project works around that: pairing is done once on a
Mac, and the pairing state is transplanted to the Playdate. After that
the Playdate talks to Muse on its own over Wi-Fi, using WebSocket and
the Noise protocol. No computer needs to stay in the loop.

## Features

- Text chat with Muse, shown as speech bubbles
- Voice notes: hold B to record, release to send (up to 20 seconds)
- Japanese text display with a bundled bitmap font (kana and JIS level 1 kanji)
- A little meat Jolly avatar that bobs on the left rail
- Connection status, clock, and battery in the header
- Crank to scroll the conversation, A to send a hello / reconnect

## How pairing works

Bluetooth is only needed for the first pairing. A small Mac helper
advertises as a Muse Gadget over BLE so the Muse iPhone app can pair
with it. One catch: a 16 character gadget name plus a 128 bit service
UUID does not fit in a 31 byte BLE advertisement, and macOS silently
drops the name. The helper alternates between name only and UUID only
advertisements, which the app picks up fine.

Pairing produces `pairing.json` (plus your SDK token). Copy those into
the app data folder on the Playdate:

    Data/com.hugelton.playdate-muse/pairing.json
    Data/com.hugelton.playdate-muse/sdk_token

The refresh token rotates on every refresh and the app writes it back.
Keep the state in exactly one place. Using the same pairing state on
two machines will kill it and you will have to pair again.

Never commit `pairing.json`, `identity.json`, or `sdk_token`. They are
in `.gitignore` for a reason.

## Build

You need the Playdate SDK and an arm-none-eabi gcc for the device build.

    PLAYDATE_SDK_PATH=~/Developer/PlaydateSDK make simulator
    PLAYDATE_SDK_PATH=~/Developer/PlaydateSDK make device

Sideload `PlaydateMuse.pdx` into `Games/` on the Playdate (datadisk
mode via `pdutil`), put the pairing state in the data folder as
above, launch, allow Wi-Fi and microphone access, and hold B to talk.

## Limitations

- This uses an undocumented Muse link protocol. It may break if Meta
  changes it.
- Japanese replies render with the bundled font; characters outside
  kana and JIS level 1 kanji will be missing.
- Wi-Fi sleeps when idle, so reconnecting can take a moment.
- Voice upload can pause the UI for a few seconds while encrypting.

## License

MIT. See [LICENSE](LICENSE). Bundled third party code and the font
keep their own licenses; see [NOTICE](NOTICE).

## Related

- [Bubble3DS](https://github.com/kurogedelic/Bubble3DS): talking to
  Muse on a Nintendo 3DS, the earlier sibling of this project.
