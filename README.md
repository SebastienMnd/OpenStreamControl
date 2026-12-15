# OpenStream Control — v0.1 (Phase 1 : Socle USB Natif Pur)

Socle C++20 / CMake **100 % USB Natif Pur** (zéro dépendance au SDK propriétaire Hercules) pour communiquer directement avec le **Hercules Stream 200 XLR** via WinUSB (`IF 3 Alt 1`, Bulk `EP 0x01 / 0x81`).

## Arborescence
```text
v0.1/
├── CMakeLists.txt                   # Configuration CMake C++20 (libhsm_usb + hsm_probe)
├── include/hsm/
│   ├── types.hpp                    # Structures binaires HSM02 (en-tête 12 o, DSP 88 o, Mixeur 40 o, LEDs, LCD)
│   ├── transport.hpp                # Interface abstraite IDeviceTransport (prête pour Stream 100 & libusb)
│   └── stream200_xlr.hpp            # Driver WinUSB natif Stream 200 XLR
├── src/
│   └── stream200_xlr_winusb.cpp     # Implémentation WinUSB (SetupAPI, EP0 handshake, Bulk RPC, WriteNewFrame)
└── tools/hsm_probe/
    └── main.cpp                     # CLI de diagnostic live (info, poll boutons/encodeurs, scan 17 LEDs, mire 4x3 LCD)
```

## Compilation (MSVC + CMake)
```powershell
cmake -S . -B build -G Ninja
cmake --build build
```

## Utilisation de `hsm_probe` (fermer `Stream-control.exe` avant)
```powershell
.\build\hsm_probe.exe --info      # Vérifie le handshake EP0 (version protocole + tailles buffers TX/RX)
.\build\hsm_probe.exe --poll      # Affiche en direct les octets modifiés lors des appuis boutons / rotations encodeurs
.\build\hsm_probe.exe --led-scan  # Allume une par une les 17 LEDs (bits 0..16) pour relever le mapping physique
.\build\hsm_probe.exe --test-lcd  # Envoie une mire 4×3 (12 Tiles) 480×272 RGB565 directement sur l'écran LCD
```
