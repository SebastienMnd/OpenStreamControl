# Résultats Scan des 17 LEDs — Hercules Stream 200 XLR

| Bit | Masque | Allumée | Note utilisateur | Deltas contrôle associé |
| --- | --- | --- | --- | --- |
| 0 | `0x00001` | Oui | bouton 1 | `off 0x01: 00->01 (xor 01)` |
| 1 | `0x00002` | Oui | bouton 2 | `off 0x01: 00->02 (xor 02)` |
| 2 | `0x00004` | Oui | bouton 3 | `off 0x01: 00->04 (xor 04)` |
| 3 | `0x00008` | Oui | bouton 4 | `off 0x01: 00->08 (xor 08)` |
| 4 | `0x00010` | Oui | volume 1/8 | `off 0x00: 00->10 (xor 10), off 0x5A: 00->40 (xor 40)` |
| 5 | `0x00020` | Oui | volume 2/8 | `off 0x00: 00->10 (xor 10), off 0x5A: 40->00 (xor 40)` |
| 6 | `0x00040` | Oui | volume 3/8 | `off 0x00: 00->10 (xor 10), off 0x5A: 00->40 (xor 40)` |
| 7 | `0x00080` | Oui | volume 4/8 | `off 0x00: 00->10 (xor 10), off 0x5A: 40->00 (xor 40)` |
| 8 | `0x00100` | Oui | volume 5/8 | `off 0x00: 00->10 (xor 10), off 0x5A: 00->40 (xor 40)` |
| 9 | `0x00200` | Oui | volume 6/8 | `off 0x00: 00->10 (xor 10), off 0x5A: 40->00 (xor 40)` |
| 10 | `0x00400` | Oui | volume 7/8 | `off 0x00: 00->10 (xor 10), off 0x5A: 00->40 (xor 40)` |
| 11 | `0x00800` | Oui | volume 8/8 | `off 0x00: 00->10 (xor 10), off 0x5A: 40->00 (xor 40)` |
| 12 | `0x01000` | Oui | audience | `off 0x00: 00->04 (xor 04), off 0x55: 01->00 (xor 01)` |
| 13 | `0x02000` | Oui | creator | `off 0x00: 00->04 (xor 04), off 0x55: 00->01 (xor 01)` |
| 14 | `0x04000` | Oui | link | `off 0x00: 00->08 (xor 08)` |
| 15 | `0x08000` | Oui | switch page | `off 0x00: 00->02 (xor 02)` |
| 16 | `0x10000` | Oui | panic/mute | `off 0x00: 00->01 (xor 01)` |
