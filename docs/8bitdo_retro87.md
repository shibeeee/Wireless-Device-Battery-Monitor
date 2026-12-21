# 8BitDo Retro 87 Mechanical Keyboard

## Scope and hardware validation

This driver supports the 8BitDo Retro 87 Mechanical Keyboard X on its 2.4 GHz
receiver (`2DC8:202E`, product string "8BitDo Retro 87 Adapter X") and over its
USB cable (`2DC8:2028`, "8BitDo Retro 87 Keyboard X"). The receiver uses the
same product ID as the Ultimate 3-mode controller, so the keyboard is
recognised by its keyboard collection (`0001:0006`) and is polled first in
`eightbitdo.cpp`. Controllers on `202E` have a gamepad collection and are
handled by the controller code as before.

Tested on Windows 11 with BatteryHub `--list`:

```
8BitDo Retro 87 Keyboard  [2.4 GHz receiver]  100%   (8bitdo:retro87)
```

The raw battery byte read 96 on battery, 100 after charging on the cable, and
stayed at 100 through the receiver after the cable was unplugged, then
dropped to 99 with use.

## Protocol

Source: USB capture (Wireshark + USBPcap) of 8BitDo Ultimate Software V2.

Both product IDs expose a vendor collection `FFA0:0001` with 64-byte input
and output reports. Requests use output report `81`, answers come back as
input report `02`. Only these two read-only requests are sent:

| Request | Answer | Meaning |
|---|---|---|
| `81 04 0B` | `02 04 03 0B 01 00 00 00 00 00 LL` | `LL` = 1 while the keyboard is linked to the receiver, 0 when it is off or on its cable. The cable does not answer this request. |
| `81 04 0A` | `02 04 03 0A 06 00 00 00 00 00 PP 6B 00 00 00 02` | `PP` = battery percent (byte 10, 0-based). |

`02 04 C0` is the receiver's "not available" answer (seen while the keyboard is
on its cable). The receiver also pushes `02 04 03 09 10` on its own; those
reports are ignored. Each request waits at most 300 ms.

When the receiver says the keyboard is not linked, the receiver is claimed
but nothing is shown; the cable entry (same key `8bitdo:retro87`) carries the
reading instead.

## Not supported yet

- **Retro 18 Numpad** (`2DC8:5204`): same `FFA0` collection layout, but it did
  not answer `81 04 0B` / `81 04 0A`, so it is not probed.
- **Retro R8 Mouse** receiver (`2DC8:5206`): the vendor software talks to it on
  `FF00:0001` (64-byte reports, no report ID; requests `01 <group> <cmd> 01`,
  answers `01 <group> <cmd> 11 <data>`), but no reply changed between readings
  taken on battery and on the charging dock, and the software shows no battery
  level for it. Its battery location is unknown.
