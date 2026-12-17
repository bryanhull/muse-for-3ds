# Third-party code

| Component | Location | Upstream | License |
|---|---|---|---|
| mbedTLS 3.6.8 | `third_party/mbedtls` | github.com/Mbed-TLS/mbedtls (tag `mbedtls-3.6.8`) | Apache-2.0 |
| cJSON | `third_party/cjson` | github.com/DaveGamble/cJSON | MIT |
| QRCode | `third_party/qrcode` | github.com/ricmoo/QRCode | MIT |
| noise_core (Noise XX + transport + ServiceCodec + MbedtlsCryptoBackend) | `third_party/noise_core` | `muse-esp32-unchained/esp32/components/noise_core` (Copyright Meta Platforms, Apache-2.0) | Apache-2.0 |
| DigiCert Global Root G2 / GTS Root R4 certs | `include/ca_certs.h` | copied from `muse-gadget-psp/link/certs` (public root certs) | public |
| stb_image 2.34 (JPEG decode only) | `third_party/stb/stb_image.h` | github.com/nothings/stb (master) | public domain / MIT |

Project-local overrides:

- `include/muse_mbedtls_config.h` — mbedTLS config for the 3DS: hardware entropy
  via `sslcGenerateRandomData`, wall clock + ms clock via `osGetTime()`, no
  filesystem, no net/timing helpers, no persistent PSA store.
- `source/sys_platform.c` — implements `mbedtls_hardware_poll`, `platform_time`,
  `mbedtls_ms_time`.
- `third_party/cjson/test.c` was removed (duplicate `main`).
- `PsaCryptoBackend.*` from noise_core was not vendored (ESP32 PSA specific).

Wire-protocol behaviour follows the public references:

- `facebookincubator/muse-gadget-sdk` (Linux Python client: `musegadget/noise/*`;
  `muse_api.py` documents the VM wake call, `POST /vm/wake` on the device API)
- `dan1t0/muse-esp32-unchained` (web-session auth chain + chat session)
- `muse-gadget-psp` (handheld no-BLE precedent)

The app's web-session VM wake (`POST https://muse.ai/api/hatch/vm/wake` with
the `hatch_sess` cookie and the browser `Sec-Fetch-Site/Mode/Dest` headers,
body `{"vm_id","retry_count"}`) mirrors the muse.ai web client, which sends the
same request before dialling the gateway whenever the VM is suspended.
