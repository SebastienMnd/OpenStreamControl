# Notes de version — OpenStreamControl

Toutes les évolutions notables de **OpenStreamControl** (dédié au **Hercules Stream 200 XLR**) sont documentées dans ce fichier.

---

## [v0.5.1] — Correctifs Casque Creator/Audience, Notes de version & Nettoyage

### Correctifs majeurs (Hercules Stream 200 XLR)
- **Commutation casque Creator / Audience** : identification et intégration du bit matériel exact (`Hsm02MixerSwitch::HeadphonesCreator = 0x04`, bit 2) qui bascule physiquement la sortie casque entre le bus **Creator** (`canaux 0..7`) et le bus **Audience** (`canaux 8..15`) au démarrage et à chaque appui sur le bouton physique.
- **Lecture de l'état physique Creator / Audience** : correction du décodage de l'octet `raw[85]` en masquant strictement le bit 0 (`(raw[85] & 0x01u) != 0`), évitant le blocage en mode Creator lorsque le bit 1 (`0x02`) est actif.
- **Routage Line-Out** : séparation stricte du masque `RoutingMask` (`0x78`) sans altération des autres bits de contrôle.

### Nouveautés & Documentation
- **Notes de version intégrées** dans l'onglet **Paramètres → À propos** de l'application.
- **Guide développeur SDK** complet (`sdk/GUIDE_DEVELOPPEUR_SDK.md`) avec exemple de plugin C++20 pas-à-pas.
- **README illustré & nettoyage du dépôt** : ajout de 3 schémas SVG (`docs/images/`) et suppression des scripts de diagnostic temporaires.

---

## [v0.5.0] — Portage Multiplateforme & CI/CD 3 OS

### Nouveautés
- **Portage multiplateforme** :
  - Transport USB `libusb-1.0` (`src/stream200_xlr_libusb.cpp`) + règles udev Linux (`packaging/linux/99-hercules-stream200xlr.rules`).
  - Backends audio POSIX (`PipeWire` / `PulseAudio` sur Linux, `CoreAudio` sur macOS) et `PluginManager` POSIX (`fork`/`execvp`/`pipe`).
  - Shells natifs **Linux GTK3 + WebKit2GTK** (`apps/desktop/main_linux.cpp`) et **macOS Cocoa + WKWebView** (`apps/desktop/main_macos.mm`).
- **Packaging & CI/CD 3 OS** : installeur Windows Inno Setup 6, AppImage Linux, DMG macOS et workflow GitHub Actions (`.github/workflows/ci-release.yml`).

---

## [v0.4.0] — Écosystème Plugins JSON-RPC 2.0, SDK C++20 & Boutique GitHub

### Nouveautés
- **Moteur de plugins JSON-RPC 2.0 (NDJSON)** avec **démarrage paresseux** (0 Mo RAM en veille) et arrêt propre garanti (Win32 Job Object).
- **SDK C++20 header-only** (`sdk/cpp/osc_plugin_sdk.hpp`) avec client HTTP/TLS natif, SHA-256/Base64 et héritage des paramètres globaux.
- **8 plugins natifs C++20 autonomes** (zéro Python / runtime externe) :
  - **OBS Studio** (WebSocket v5 + auth SHA-256)
  - **Discord** (Named Pipe Local RPC IPC + widget Membres vocal `2×2` + Webhook)
  - **Twitch** (API Helix + widget **Tchat Twitch Live `2×2`** via IRC WebSocket anonyme)
  - **Spotify** (Web API + repli touches média Windows + volume encodeur)
  - **Proxmox VE** (TLS auto-signé + API Token, nœuds CPU/RAM, contrôle VM/LXC)
  - **Uptime Kuma** (page de statut UP/Total + latence)
  - **Météo Live** (Open-Meteo sans clé API)
  - **Webhook / HTTP** (`GET / POST / PUT` + en-têtes personnalisés)
- **Boutique GitHub intégrée** (Plugins & Thèmes) avec téléchargement HTTPS et vérification **SHA-256**.
- **Ergonomie UI** : modal de paramètres globaux par plugin (`⚙`), verrouillage dynamique des actions non configurées (`requiresSettings`), tailles minimales de tiles (`minWidth`/`minHeight`), suppression via touche `Suppr`, infobulles et catégories repliées par défaut.
- **Correctifs audio** : mapping exact du routage Line-Out (`0x08` Audience, `0x10` Creator, `0x20` Micro, `0x40` Line-In), canal `AudienceChat` (`ch 14`), et contrôle du micro par bus (Creator / Audience / Les deux).

---

## [v0.3.0] — Application Desktop, Rack DSP XLR & Mixeur Double Bus

### Nouveautés
- **Application Desktop native** (Win32 + Edge WebView2) avec interface Bento épurée, icône Windows dédiée, réduction en **barre des tâches (Tray)**, démarrage avec Windows et vérification automatique des mises à jour HTTPS.
- **Mixeur double bus Creator / Audience** indépendant avec vu-mètres doubles (`C`/`A`), contrôle par bus et **Routing d'applications Windows** (glisser-déposer + réinitialisation).
- **Rack DSP Micro XLR** interactif : Gain préampli, Noise Gate, **Égaliseur paramétrique 6 bandes** avec spectre micro temps réel, Compresseur, Limiteur, presets micro personnalisés et **assistant de calibration guidé**.
- **Actions & Télémétrie avancées** : raccourcis clavier, lanceur d'applications, multi-actions, changement de périphérique audio, mix instantané, zoom/défilement, moniteurs **CPU / RAM / GPU**, débit réseau, horloge/date, chronomètre, indicateur de page et preset micro actif.
- **Optimisations performance** : chemin USB zéro-allocation, dirty-swap LCD zéro-copie, cache d'icônes IPC (-85 % trafic JSON) et mise en veille CPU lorsque la fenêtre est minimisée.

---

## [v0.2.0] — Moteur Core, Compositeur LCD 4×3 & Audio WASAPI

### Nouveautés
- **Compositeur vectoriel Blend2D** (480×272 RGB565) sur grille `4×3` avec vu-mètres verticaux/horizontaux, pourcentage de volume et multi-thèmes.
- **Intégration WASAPI Windows** : niveaux temps réel, contrôle média (`Play/Pause`, `Suivant`, `Précédent`), sensibilité et zone morte configurables sur les encodeurs, déduplication mute matériel/WASAPI.
- **Synchronisation matérielle au démarrage** de l'état Creator/Audience avant l'envoi de la première trame LCD.

---

## [v0.1.0] — Socle USB Natif Pur (Hercules Stream 200 XLR)

### Nouveautés
- **Bibliothèque `libhsm_usb`** en C++20 pur sur **WinUSB** (zéro SDK Hercules).
- Support complet du protocole `HSM02` : framebuffer LCD 480×272 RGB565, 17 LEDs, DSP micro (`cmdId 0x03`), mixeur matériel (`cmdId 0x04`), encodeurs rotatifs et détection multigestes (court / long / double clic) sur les 4 boutons inférieurs.
