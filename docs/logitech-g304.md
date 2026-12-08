# Logitech G304 on the LIGHTSPEED receiver

The G304 (`046D:C53F` LIGHTSPEED receiver, product string "USB Receiver") is handled by the
generic HID++ 2.0 driver in `src/drivers/logitech.cpp` — there is no per-model code. This note
records what the hardware actually does, because two of those details are unusual enough to break
a driver that assumes the common case.

Captured on Windows with raw HID reads/writes on the receiver's two vendor collections.

## Collections

| Collection | Page:Usage | In / Out | Role |
|---|---|---|---|
| Short | `FF00:0001` | 7 / 7 | HID++ short report (`0x10`) |
| Long | `FF00:0002` | 20 / 20 | HID++ long report (`0x11`) |
| | `FF00:0004` | 32 / 32 | unused |
| | `FFBC:0088`, `0001:0002`, `0001:0080`, keyboard `MI_00` | | unrelated |

## The receiver is not a directly attached device

A HID++ 2.0 ping to index `0xFF` is answered with a **HID++ 1.0 "invalid sub id" error**, so the
driver's direct-connection probe fails and it falls through to scanning receiver slots 1..6:

    -> 10 FF 00 1D 00 00 5A
    <- 10 FF 8F 00 1D 01 00

That is the correct path. The paired mouse sits on index 1.

## The mouse answers only on the long report

This is the trap: a **short** ping to the occupied slot returns nothing at all, while the same ping
as a **long** report is answered immediately.

    -> 10 01 00 1D 00 00 5A          (short)   no reply, times out
    -> 11 01 00 1D 00 00 5A          (long)    11 01 00 1D 04 02 5A

The reply's `p[0] = 4` (protocol version) and `p[1] = 2` (feature count) satisfy the driver's
"this index has a device" test. Empty slots 2..6 answer on the long channel with the HID++ 2.0
error `FF ... 08` ("no device on this index"), and the receiver itself keeps returning `8F`.

## Battery: BATTERY_STATUS only

| Feature | Index | Result |
|---|---|---|
| `0x1004` UNIFIED_BATTERY | — | absent |
| `0x1000` BATTERY_STATUS | `0x05` | **present**, level in `p[0]` |
| `0x1001` BATTERY_VOLTAGE | — | absent |
| `0x1F20` ADC | — | absent |

    -> 11 01 05 0D
    <- 11 01 05 0D 5A 32 00      90%, next level 50%, status 0 (discharging)

So the level comes from the `0x1000` branch and no voltage table is involved.

## Identity

`DEVICE_NAME` (`0x0005`) is at feature index `0x03` and returns
"G304 Lightspeed Wireless Gaming Mouse" (type `0x03` = mouse).
`DEVICE_INFORMATION` (`0x0003`) is at index `0x02` with unit id `C52F4371`, which gives the
stable key `logi:unit:C52F4371` — the same key whether the mouse is reached through the receiver
or over its charging cable.

## What the app shows

One entry, `Logitech G304 Lightspeed Wireless Gaming Mouse`, via "Logitech receiver", with the
percentage from `0x1000` and `graceSec = 1800` (a receiver device drops off the link while it
sleeps). Covered by `tests/logitech_g304_lightspeed_test.cpp`.
