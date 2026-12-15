# Résultats Scan Boutons & Encodeurs — Hercules Stream 200 XLR

- **Trame repos (`cmdId=0x01`)** : 92 octets (`00 00 00 00 00 20 99 45 00 00 00 00 00 00 00 00 00 00 C8 43 00 00 FA 43 00 00 5C 42 00 00 16 45 00 00 00 00 00 00 00 00 00 E0 DD 45 00 E0 DD 45 00 E0 DD 45 00 60 9F 45 00 38 BD 45 00 E0 AB 45 00 E0 DD 45 00 00 00 40 04 0B 25 00 B3 FF 77 00 64 00 00 00 00 01 00 00 CC 8E 00 00`)

| ID | Action | Statut | Deltas observés |
| --- | --- | --- | --- |
| `enc1_cw` | Encodeur 1 (gauche sous ecran) -> TOURNEZ A DROITE (3 crans) | Capturé | `off 0x05: 20->B0 (xor 90), off 0x06: 99->9B (xor 02), off 0x48: 04->09 (xor 0D)` |
| `enc1_ccw` | Encodeur 1 (gauche sous ecran) -> TOURNEZ A GAUCHE (3 crans) | Capturé | `off 0x05: 08->D8 (xor D0), off 0x06: B0->AF (xor 1F), off 0x48: 3E->3D (xor 03)` |
| `enc1_click` | Encodeur 1 (gauche sous ecran) -> APPUYEZ (clic) | Capturé | `off 0x02: 00->01 (xor 01), off 0x58: CC->CD (xor 01), off 0x5A: 00->01 (xor 01)` |
| `enc2_cw` | Encodeur 2 (2e sous ecran) -> TOURNEZ A DROITE (3 crans) | Capturé | `off 0x1D: 00->80 (xor 80), off 0x1E: 16->22 (xor 34), off 0x4A: 25->33 (xor 16)` |
| `enc2_ccw` | Encodeur 2 (2e sous ecran) -> TOURNEZ A GAUCHE (3 crans) | Capturé | `off 0x1D: A0->80 (xor 20), off 0x1E: 5E->54 (xor 0A), off 0x4A: 7C->72 (xor 0E)` |
| `enc2_click` | Encodeur 2 (2e sous ecran) -> APPUYEZ (clic) | Capturé | `off 0x02: 00->02 (xor 02), off 0x58: CD->8D (xor 40)` |
| `enc3_cw` | Encodeur 3 (3e sous ecran) -> TOURNEZ A DROITE (3 crans) | Capturé | `off 0x16: FA->16 (xor EC), off 0x17: 43->44 (xor 07), off 0x4C: B3->BF (xor 0C)` |
| `enc3_ccw` | Encodeur 3 (3e sous ecran) -> TOURNEZ A GAUCHE (3 crans) | Capturé | `off 0x15: 40->00 (xor 40), off 0x16: EC->C8 (xor 24), off 0x4C: 24->16 (xor 32)` |
| `enc3_click` | Encodeur 3 (3e sous ecran) -> APPUYEZ (clic) | Capturé | `off 0x02: 00->04 (xor 04), off 0x4C: C4->BF (xor 7B), off 0x58: 8D->9D (xor 10)` |
| `enc4_cw` | Encodeur 4 (droite sous ecran) -> TOURNEZ A DROITE (3 crans) | Capturé | `off 0x1A: 5C->96 (xor CA), off 0x1B: 42->43 (xor 01), off 0x4E: 77->88 (xor FF)` |
| `enc4_ccw` | Encodeur 4 (droite sous ecran) -> TOURNEZ A GAUCHE (3 crans) | Capturé | `off 0x1A: C8->96 (xor 5E), off 0x4E: F0->DC (xor 2C)` |
| `enc4_click` | Encodeur 4 (droite sous ecran) -> APPUYEZ (clic) | Capturé | `off 0x02: 00->08 (xor 08), off 0x58: 9D->BD (xor 20)` |
| `btn_bottom_1` | Bouton d'action bas 1 (gauche) -> APPUYEZ | Capturé | `off 0x01: 00->01 (xor 01)` |
| `btn_bottom_2` | Bouton d'action bas 2 -> APPUYEZ | Capturé | `off 0x01: 00->02 (xor 02)` |
| `btn_bottom_3` | Bouton d'action bas 3 -> APPUYEZ | Capturé | `off 0x01: 00->04 (xor 04)` |
| `btn_bottom_4` | Bouton d'action bas 4 (droite) -> APPUYEZ | Capturé | `off 0x01: 00->08 (xor 08)` |
| `vol_knob_click` | Molette Volume Sortie -> APPUYEZ (ou [S] si non cliquable) | Capturé | `off 0x00: 00->10 (xor 10), off 0x5A: 01->41 (xor 40)` |
| `btn_creator_aud` | Bouton CREATOR / AUDIENCE -> APPUYEZ (ou [S] si absent) | Capturé | `off 0x00: 00->04 (xor 04), off 0x55: 01->00 (xor 01)` |
| `btn_link` | Bouton LINK -> APPUYEZ (ou [S] si absent) | Capturé | `off 0x00: 00->08 (xor 08)` |
| `btn_panic_mute` | Bouton PANIC / MUTE ALL -> APPUYEZ (ou [S] si absent) | Capturé | `off 0x00: 00->01 (xor 01)` |
| `btn_page` | Bouton PAGE -> APPUYEZ (ou [S] si absent) | Capturé | `off 0x00: 00->02 (xor 02)` |
| `vol_knob_min` | Tournez la molette de volume a fond a GAUCHE (butee MIN), puis appuyez sur [Entree] | Capturé | `off 0x05: 20->00 (xor 20), off 0x06: 99->61 (xor F8), off 0x16: FA->20 (xor DA), off 0x17: 43->41 (xor 02), off 0x1A: 5C->E0 (xor BC), off 0x1B: 42->41 (xor 03), off 0x1D: 00->80 (xor 80), off 0x1E: 16->10 (xor 06), off 0x48: 04->E7 (xor E3), off 0x49: 0B->0A (xor 01), off 0x4A: 25->4D (xor 68), off 0x4C: B3->BD (xor 0E), off 0x4E: 77->55 (xor 22), off 0x55: 01->00 (xor 01), off 0x58: CC->BD (xor 71), off 0x5A: 00->41 (xor 41)` |
| `vol_knob_mid` | Placez la molette de volume au MILIEU (~50 %), puis appuyez sur [Entree] | Capturé | `off 0x45: 00->F0 (xor F0), off 0x46: 00->D9 (xor D9), off 0x47: 40->45 (xor 05), off 0x5A: 41->01 (xor 40)` |
| `vol_knob_max` | Tournez la molette de volume a fond a DROITE (butee MAX), puis appuyez sur [Entree] | Capturé | `off 0x45: 00->20 (xor 20), off 0x46: 00->1C (xor 1C), off 0x47: 40->46 (xor 06), off 0x5A: 41->01 (xor 40)` |
