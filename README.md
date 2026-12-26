# Playdate-Muse

Muse Gadget on Panic Playdate, no relay. Pairing state is transplanted
(BLE is first-pairing only; operation is Wi-Fi + Noise over WSS).

## Status 2026-12-26
- Phase 1 proof done on Mac: refresh -> fetch_vms -> Noise XX ->
  link.register (node gadget-70ba49) -> chat round trip OK.
  Note: named session_id subscribe returns HTTP 400; uuid session_id works
  (404 = fresh side chat, send first, then subscribe).
- Phase 2 scaffold: C app, TCP+SSL probe to hatch.metaaivm.com:443,
  status text, crank scroll, A = reconnect. Simulator pdx builds.
- Pairing state is NOT in the pdx and never committed. Single home only:
  refresh token rotates, write back every refresh.

## Build
PLAYDATE_SDK_PATH=~/Developer/PlaydateSDK make simulator   # Simulator pdx
PLAYDATE_SDK_PATH=~/Developer/PlaydateSDK make device      # needs arm-none-eabi-gcc

## Next
WebSocket upgrade + Noise_XX_25519_AESGCM_SHA256 (Monocypher-class crypto)
+ envelope + link.register + chat, state in app data area.
