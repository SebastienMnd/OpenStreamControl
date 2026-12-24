# OpenStreamControl

![Version](https://img.shields.io/badge/version-v1.0.0-6366f1?style=flat-square)
![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?style=flat-square)
![Hardware](https://img.shields.io/badge/Mat%C3%A9riel-Hercules%20Stream%20200%20XLR-22d3ee?style=flat-square)
![Platforms](https://img.shields.io/badge/OS-Windows%20%7C%20Linux%20%7C%20macOS-10b981?style=flat-square)
![License](https://img.shields.io/badge/USB-100%25%20Natif%20Pur-f59e0b?style=flat-square)

**OpenStreamControl** est une application open-source légère en **C++20** conçue exclusivement pour le contrôleur audio **Hercules Stream 200 XLR** (`VID_06F8&PID_E054`).
Elle communique directement en **USB natif pur** (WinUSB sur Windows, `libusb-1.0` sur Linux/macOS) sans aucun SDK propriétaire, offrant un contrôle complet de l'écran LCD 480×272, du mixeur matériel double bus **Creator / Audience**, du **Rack DSP XLR** et d'un écosystème de **plugins natifs C++20**.

> **Compatibilité matérielle :** OpenStreamControl prend en charge **exclusivement le Hercules Stream 200 XLR**.

![Interface OpenStreamControl](docs/images/ui_overview.svg)

---

## Fonctionnalités principales

### Interface & Contrôleur LCD 480×272
- **Écran LCD temps réel (Blend2D RGB565)** : grille personnalisable `4×3` (12 cellules), widgets redimensionnables (`1×1` jusqu'à `4×3`), multi-pages illimitées et thèmes visuels.
- **Glisser-déposer intuitif** : attribuez ou inversez vos actions, encodeurs et widgets LCD par simple drag-and-drop ; touche `Suppr` avec confirmation.
- **4 Encodeurs rotatifs + 4 Boutons multigestes** : chaque bouton inférieur gère **3 gestes indépendants** (**appui court**, **appui long**, **double clic**) ; sensibilité et zone morte des encodeurs réglables.
- **17 LEDs physiques synchronisées** : anneau de volume et indicateurs **CREATOR / AUDIENCE** synchronisés en temps réel.

### Mixeur Audio Double Bus & Rack DSP XLR
![Architecture Audio Double Bus et DSP](docs/images/architecture_audio_dsp.svg)

- **Double bus matériel indépendant (Creator & Audience)** :
  - Volumes et mutes séparés pour chaque source (`Microphone`, `Chat`, `Game`, `Music`, `System`, `Aux`, `Line-In`, `Optique`).
  - **Commutation casque matérielle** instantanée (bit `0x04`) synchronisée avec le bouton physique **CREATOR / AUDIENCE**, les LEDs, l'écran LCD et les encodeurs.
  - **Vu-mètres doubles (C/A)** sur le LCD indiquant le bus actif et le niveau réel de chaque bus.
- **Routage LINE-OUT matériel** : envoyez indépendamment **Audience**, **Creator**, **Microphone XLR** ou **Line-In** vers la sortie jack arrière (idéal en configuration double PC), avec action **Mute Line-Out** dédiée.
- **Routing d'applications Windows** : glissez-déposez vos applications ouvertes vers `Game`, `Music`, `Chat`, `System` ou `Aux` avec synchronisation WASAPI en temps réel.
- **Rack DSP Micro XLR complet** : Gain préampli, Noise Gate, **Égaliseur paramétrique 6 bandes** interactif avec spectre micro temps réel, Compresseur, Limiteur, **presets micro** enregistrables et **assistant de calibration guidé**.

### Actions & Affichages natifs
- **Actions** : Mixeur (canal / entrée / application), Mute sorties (`Creator`, `Audience`, `Line-Out`), Mix instantané, Presets micro, Navigation pages, Multimédia (`Play/Pause`, `Suivant`, `Précédent`), Luminosité & Thème LCD, Raccourci clavier, Lancer une application, Multi-actions, Changement de périphérique audio, Zoom/Défilement, Chronomètre.
- **Affichages LCD** : VU-mètre source (simple ou double bus C/A), État Mute (jusqu'à 3 sources par tile), Bus actif (`CREATOR / AUDIENCE`), Source Line-Out, Luminosité, Média en cours, Moniteur **CPU / RAM**, Moniteur **GPU**, Débit réseau, Heure & Date, Chronomètre, Indicateur de page, Preset micro actif.

---

## 8 Plugins Natifs C++20 inclus (Zéro dépendance externe)

Chaque plugin est un exécutable C++20 autonome (~200–370 Ko) communiquant via **JSON-RPC 2.0 (NDJSON)** avec **démarrage paresseux** (0 Mo de RAM tant qu'il n'est pas placé sur une page) et paramètres globaux accessibles depuis l'icône `⚙` de sa catégorie :

| Plugin | Fonctionnalités | Guide de configuration |
| --- | --- | --- |
| **OBS Studio** | WebSocket v5 natif (auth SHA-256), changement de scène, Stream/Record, Mute source, widget statut Live. | [obs-studio.md](docs/plugins/obs-studio.md) |
| **Discord** | IPC Local RPC natif (`\\.\pipe\discord-ipc-*`), Mute/Deafen, **widget Membres du salon vocal (2×2)**, Webhook. | [discord.md](docs/plugins/discord.md) |
| **Twitch** | API Helix (marqueur, clip, pub) + **widget Tchat Twitch Live (2×2)** via IRC WebSocket anonyme (sans OAuth requis). | [twitch.md](docs/plugins/twitch.md) |
| **Spotify** | Contrôle lecture, volume encodeur, titre en cours (Web API + repli touches média Windows). | [spotify.md](docs/plugins/spotify.md) |
| **Proxmox VE** | TLS natif (certificats auto-signés supportés), statut CPU/RAM des nœuds, contrôle et état des VM / LXC. | [proxmox.md](docs/plugins/proxmox.md) |
| **Uptime Kuma** | Suivi de page de statut (services UP/Total, latence) sur tile LCD. | [uptime-kuma.md](docs/plugins/uptime-kuma.md) |
| **Météo Live** | Température et conditions temps réel via Open-Meteo (sans clé API). | [weather-webhook.md](docs/plugins/weather-webhook.md) |
| **Webhook / HTTP** | Requêtes `GET / POST / PUT` avec en-têtes personnalisés et mesure de latence. | [weather-webhook.md](docs/plugins/weather-webhook.md) |

> Retrouvez l'index complet et les instructions d'installation manuelle dans [docs/plugins/README.md](docs/plugins/README.md).

Une **Boutique GitHub intégrée** (*Paramètres → Plugins / Thèmes*) permet d'installer et mettre à jour des plugins et thèmes vérifiés par **SHA-256**. Vous pouvez aussi installer un plugin manuellement en copiant son dossier dans `%APPDATA%\OpenStreamControl\plugins\`.

---

## Créer son propre plugin avec le SDK C++20

![Workflow de création de plugin avec le SDK OpenStreamControl](docs/images/sdk_plugin_workflow.svg)

Le SDK header-only [sdk/cpp/osc_plugin_sdk.hpp](sdk/cpp/osc_plugin_sdk.hpp) fournit tout le nécessaire : boucle JSON-RPC 2.0 NDJSON, client HTTP/HTTPS natif (WinHTTP TLS + en-têtes personnalisés), SHA-256/Base64 et héritage automatique des paramètres globaux du plugin.

### Étapes rapides
1. **Créer le manifeste** `manifest.json` (ID, paramètres globaux, actions, widgets et `minWidth` / `minHeight`).
2. **Implémenter `main.cpp`** en incluant `osc_plugin_sdk.hpp` et en enregistrant vos callbacks `onAction`, `onEncoder` et `onTileUpdate`.
3. **Compiler** en un binaire autonome avec CMake (aucun Python ni runtime externe requis).
4. **Déployer** le dossier (`manifest.json` + exécutable) dans `%APPDATA%\OpenStreamControl\plugins\<id>\` puis cliquer sur *Recharger les plugins* dans les paramètres.

> Documentation complète et exemple pas-à-pas (plugin glycémie GlookoXT) :
> - [Guide Développeur SDK complet](sdk/GUIDE_DEVELOPPEUR_SDK.md)
> - [Référence protocole & API SDK](sdk/README.md)

---

## Installation & Compilation

### Téléchargement (recommandé)
Téléchargez le dernier installeur depuis la page [**GitHub Releases**](https://github.com/SebastienMnd/OpenStreamControl/releases) :
- **Windows x64** : `OpenStreamControl-Setup-1.0.0.exe` (installeur Inno Setup avec mises à jour HTTPS intégrées).
- **Linux x64** : archive AppImage / bundle + règle udev [packaging/linux/99-hercules-stream200xlr.rules](packaging/linux/99-hercules-stream200xlr.rules).
- **macOS Apple Silicon** : image disque `.dmg`.

### Compiler depuis les sources

#### Windows (MSVC 2022 + CMake + Ninja)
```powershell
.\build.ps1 -Config Release
# Exécutable : build\OpenStreamControl.exe
# Tests unitaires :
.\build\hsm_tests.exe
.\build\osc_core_tests.exe
```

#### Linux (Ubuntu / Debian)
```bash
sudo apt install cmake ninja-build pkg-config libusb-1.0-0-dev libgtk-3-dev libwebkit2gtk-4.1-dev
cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
```

#### macOS (Homebrew)
```bash
brew install cmake ninja pkg-config libusb
cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
```

---

## Structure du dépôt

```text
├── apps/desktop/        # Shells natifs (Win32+WebView2, Linux GTK3, macOS Cocoa) & UI HTML/CSS/JS
├── docs/
│   ├── images/          # Visuels et schémas d'architecture du README
│   └── plugins/         # Guides de configuration pas-à-pas des 8 plugins natifs
├── include/             # En-têtes publics libhsm_usb (protocole Stream 200 XLR) et osc_core
├── src/                 # Implémentation C++20 (WinUSB/libusb, Blend2D, WASAPI/POSIX, Engine, Plugins)
├── plugins/             # 8 plugins officiels C++20 (OBS, Discord, Twitch, Spotify, Proxmox, Uptime, Météo, Webhook)
├── sdk/                 # SDK C++20 header-only (osc_plugin_sdk.hpp) et guides développeur
├── store/               # Catalogues JSON GitHub (plugins & thèmes)
├── installer/           # Script Inno Setup Windows (OpenStreamControl.iss)
├── packaging/           # Scripts AppImage Linux (+ règles udev) et DMG macOS
├── tests/               # Tests unitaires C++ (hsm_tests, osc_core_tests)
├── CHANGELOG.md         # Notes de version complètes
└── CMakeLists.txt       # Build multiplateforme CMake / Ninja
```

---

## Notes de version

Consultez [CHANGELOG.md](CHANGELOG.md) pour l'historique complet des versions et nouveautés (également intégré dans **Paramètres → À propos** de l'application).
