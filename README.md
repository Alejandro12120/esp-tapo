# esp-tapo

An **ESPHome external component** to control **TP-Link Tapo** devices over their
**local API** (KLAP v2) — **no Home Assistant required, no cloud**.

The ESP talks directly to the device over plain HTTP (port 80) using KLAP v2
crypto. It supports:

- **Lights** (RGB/CCT bulbs like the L530) as an ESPHome `light` platform:
  on/off, brightness, **RGB color** and **color temperature** (2500–6500 K).
- **Plugs/switches** (P100/P110/P115…) as an ESPHome `switch` platform: on/off.

The repo also ships an example **presence fallback**: an mmWave **LD2410** radar
turns the bulb (or plug) on only when Home Assistant is unreachable.

## Features

- Local control over KLAP v2 (plain HTTP, AES-128-CBC + SHA-256, mbedTLS).
- Non-blocking: a dedicated FreeRTOS task handles handshake, commands and
  polling, so the main loop stays responsive.
- **State sync**: polls `get_device_info` (default 30 s) to mirror changes made
  from the Tapo app or a physical switch.
- "Latest wins" command coalescing — rapid triggers don't queue spam.
- Host-tested protocol layer (pure C++, mbedTLS only) against a **mock server**
  that emulates the device (`--type light|plug`).

## Prerequisites

1. The device must have been set up in the **Tapo app** — the local credentials
   are that account's email/password.
2. Enable **"Third-Party Compatibility"** in the app:
   **Me > Third-Party Services**. Without it, newer firmware rejects the
   handshake (403).
3. Assign a **static IP / DHCP reservation** to the device. The component
   expects an IPv4 literal (no DNS resolution).
4. The device needs to have synced its credentials with the cloud at least once;
   afterwards local control works without internet.

## Hardware

- ESP32 family (tested on ESP32-C3 with **ESP-IDF**; works with the Arduino
  framework too).
- An mmWave **LD2410** radar (UART) for the motion example — or any sensor /
  automation you like.
- A Tapo **L530** bulb (RGB/CCT) or any KLAP **plug/switch** (P100/P110/P115…).

## Installation

Use the `external_components` feature pointing at this repository:

```yaml
external_components:
  - source: github://Alejandro12120/esp-tapo
    components: [tapo]
```

Or copy the `components/tapo` folder into your config dir and use a local source:

```yaml
external_components:
  - source:
      type: local
      path: ../components
    components: [tapo]
```

## Configuration

### Tapo hub (one hub = one device)

```yaml
tapo:
  id: l530_hub
  host: !secret tapo_l530_host      # static IP of the device
  username: !secret tapo_username   # Tapo app account email
  password: !secret tapo_password   # Tapo app account password
  update_interval: 30s              # get_device_info polling interval
```

- **host** (**Required**, IPv4): IP of the Tapo device.
- **username** / **password** (**Required**): Tapo app account credentials.
- **update_interval** (*Optional*, default `30s`): how often to poll the device
  state. Set `0s` to disable polling.

### Light platform (RGB/CCT bulbs)

```yaml
light:
  - platform: tapo
    id: tapo_light
    name: "L530 Bulb"
    tapo_id: l530_hub
    restore_mode: RESTORE_DEFAULT_OFF
    # internal: true  # hide the entity from Home Assistant
```

Supported color modes: `RGB` and `COLOR_TEMPERATURE` (2500–6500 K). Brightness,
color and temperature changes are translated to `set_device_info` automatically.

### Switch platform (plugs)

```yaml
switch:
  - platform: tapo
    id: tapo_plug
    name: "Tapo Plug"
    tapo_id: tapo_hub
```

### Multiple devices in one file

`MULTI_CONF` is enabled, so you can repeat the `tapo:` block (one hub per
device) and bind each platform to its own hub:

```yaml
tapo:
  - id: bedroom_hub
    host: !secret tapo_bedroom_host
    username: !secret tapo_username
    password: !secret tapo_password
  - id: living_hub
    host: !secret tapo_living_host
    username: !secret tapo_username
    password: !secret tapo_password

light:
  - platform: tapo
    id: bedroom_light
    tapo_id: bedroom_hub
  - platform: tapo
    id: living_light
    tapo_id: living_hub
```

Turn several devices on at once from a single automation:

```yaml
- light.turn_on:
    id: bedroom_light
    brightness: 100%
- light.turn_on:
    id: living_light
    brightness: 100%
```

See [`examples/multi_lights.yaml`](examples/multi_lights.yaml) for a complete
multi-bulb config. Note: each hub spawns a dedicated FreeRTOS task (≈8 KB stack)
and its own polling, so keep RAM in mind on small MCUs (2–3 devices are fine on
an ESP32-C3).

## Examples

- [`examples/l530_ld2410.yaml`](examples/l530_ld2410.yaml) — LD2410 presence →
  L530 bulb, with the HA-fallback behavior.
- [`examples/switch_ld2410.yaml`](examples/switch_ld2410.yaml) — LD2410 presence
  → generic Tapo plug.
- [`examples/multi_lights.yaml`](examples/multi_lights.yaml) — two L530 bulbs in
  one file, turned on together.

Copy `examples/secrets.example.yaml` to `examples/secrets.yaml`, fill it in, then
validate and compile:

```bash
docker run --rm -v "$PWD":/config esphome/esphome:2026.7.4 config examples/l530_ld2410.yaml
docker run --rm -v "$PWD":/config esphome/esphome:2026.7.4 compile examples/l530_ld2410.yaml
```

Flash (device must be on the same network):

```bash
docker run --rm -v "$PWD":/config --network host esphome/esphome:2026.7.4 run examples/l530_ld2410.yaml
```

## Hide a device from Home Assistant

Set `internal: true` on the entity. It disappears from the API client/HA but
keeps working in ESPHome automations and lambdas.

## HA-fallback automation

Turn the device on only when no API client is connected (e.g. Home Assistant is
down), using `api::global_api_server->is_connected()`:

```yaml
binary_sensor:
  - platform: ld2410
    ld2410_id: ld2410_radar
    has_target:
      on_press:
        - if:
            condition:
              lambda: 'return !api::global_api_server->is_connected();'
            then:
              - light.turn_on:
                  id: tapo_light
                  brightness: 100%
```

To simulate an HA disconnect without turning it off: disable the ESPHome
integration entry in HA temporarily, or firewall the ESP's port `6053`.

## How it works (KLAP v2)

1. `POST /app/handshake1` (16 random bytes = `local_seed`) → the device responds
   with `remote_seed(16) + sha256(local_seed+remote_seed+auth_hash)` and a
   `TP_SESSIONID` cookie. The client verifies the hash; `auth_hash =
   sha256(sha1(email) + sha1(password))`.
2. `POST /app/handshake2` (32 bytes = `sha256(remote_seed+local_seed+auth_hash)`)
   → `200` when the session is valid. The whole handshake runs on a **single TCP
   connection** (the L530 rejects handshake2 on a new connection).
3. `POST /app/request?seq=N` with JSON encrypted in AES-128-CBC (PKCS7),
   prefixed by a 32-byte SHA-256 signature; responses decrypt the same way.

Example payloads:
- Light: `{"method":"set_device_info","params":{"device_on":true,"brightness":80}}`
- RGB: `{"device_on":true,"brightness":80,"hue":200,"saturation":80,"color_temp":0}`
- White temp: `{"device_on":true,"brightness":80,"color_temp":4000,"hue":0,"saturation":0}`
- Plug: `{"method":"set_device_info","params":{"device_on":true}}`

No TLS needed — only SHA-1/SHA-256/AES (mbedTLS).

## Development

Host tests (crypto + protocol against the mock L530 server) run in a container
(the host lacks `libmbedtls-dev`):

```bash
docker build -f Dockerfile.test -t esp-tapo-test .
docker run --rm -v "$PWD":/workspace -w /workspace/tests esp-tapo-test make test
```

> Run `make clean` first if stale `.o` files exist (host-produced objects break
> the link inside the container).

Or locally, with `g++` + `libmbedtls-dev` + Python + `pip install cryptography`:

```bash
make -C tests run
```

### Repository layout

```
components/tapo/             the ESPHome component
  __init__.py                hub config (host, username, password, update_interval)
  light.py / switch.py       platform schemas
  tapo_cipher.*              KLAP v2 AES-128-CBC + PKCS7 + key derivation
  tapo_client.*              KLAP v2 handshake + encrypted requests (pure C++)
  tapo_http.*                binary-safe HTTP response parser
  tapo_transport_esphome.*   HTTP over esphome::socket (firmware)
  tapo_hub.*                 FreeRTOS task + "latest wins" queue + polling
  tapo_light.*               LightOutput (RGB + COLOR_TEMPERATURE)
  tapo_switch.*              Switch (on/off)
examples/                    ready-to-use ESPHome configs
mock/                        Tapo device mock (KLAP v2 server-side) for tests
tests/                       host tests (cipher round-trip, light + plug flows)
```

## Troubleshooting

- **Handshake failed: "invalid credentials"**: double-check the Tapo app
  email/password and that "Third-Party Compatibility" is enabled.
- **Handshake1 HTTP 403**: check the device IP and the Third-Party toggle.
- **No connection**: the device must be on the same network and reachable
  (`ping`); on old firmware the toggle may take a moment to apply.
- **State out of sync**: lower `update_interval` (e.g. `10s`).
- On boot the light writes its initial state (per `restore_mode`) to the bulb;
  the first poll (~30 s) re-syncs it with the real state.

## Limitations

- ~0.5–2 s latency per command (TCP + handshake + AES); no smooth transitions —
  `set_device_info` applies changes directly.
- Don't use ESPHome light effects (they would spam the device).
- One hub = one device (repeat the `tapo:` block via `MULTI_CONF` for more).
- No energy monitoring (P110 W/V/A) and no multi-outlet power strips (P300) yet.
- Only KLAP v2; very old firmware (legacy RSA "passthrough") is not supported.

## License

[MIT](LICENSE)
