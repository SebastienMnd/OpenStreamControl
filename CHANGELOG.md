# Notes de version — OpenStreamControl

Toutes les évolutions notables du **cœur d'OpenStreamControl** (dédié au **Hercules Stream 200 XLR**) sont documentées dans ce fichier.

> **Note :** Les plugins sont des **projets indépendants** distribués et versionnés séparément (via la Boutique GitHub intégrée) ; leurs évolutions ne figurent pas dans les notes de version du cœur du logiciel à partir de la `v1.0.0`.

---

## [v1.0.6] — Courbe de volume interactive des canaux

### Nouveautés
- **Onglet `Paramètres → Courbe des canaux`** : éditeur de courbe de volume manipulable directement à la souris (`y = x^γ`, glisser ↑↓ sur la courbe comme l'égaliseur, double-clic pour revenir en linéaire), avec 4 presets (*Linéaire*, *Exponentielle douce*, *Exponentielle forte*, *Logarithmique*) et aperçu en direct (`%` + gain DSP en `dB`).
- **Application temps réel & persistance** : la courbe (`general.volumeCurveGamma`) s'applique instantanément aux bus **Creator**, **Audience** et au Mélangeur audio de Windows, et est enregistrée dans `config.json`.

---

## [v1.0.5] — Correctif chargement et sauvegarde de la configuration UI

### Correctifs
- **Persistance des widgets, boutons et encodeurs** : ajout de `escHtml()` manquant dans `populateAppearanceSelects()`, qui interrompait `applyBackendConfig()` au chargement de l'interface et empêchait le rechargement et la sauvegarde des tuiles, boutons et encodeurs.
- **Protection & sérialisation complète** : verrou `backendConfigLoaded` avant toute écriture de `config.json`, conversion systématique des paramètres de boutons en chaînes et préservation des encodeurs de plugins (`plugin:...`).

---

## [v1.0.4] — Personnalisation de la police LCD, Onglet Apparence & Synchro audio Creator/Windows

### Nouveautés
- **Sélecteur de police LCD pour le Stream 200 XLR** : détection automatique des polices TrueType / OpenType système (`.ttf` / `.otf`) avec appariement Regular/Bold, import de police personnalisée et chargement à chaud dans le moteur Blend2D (`general.lcdFont`).
- **Onglet « Apparence » dans les paramètres** : regroupe le sélecteur déroulant de **Thème LCD**, le sélecteur déroulant de **Police LCD** (+ Parcourir) et le mode d'interface (*Sombre / Clair / Système*), en remplaçant l'ancien onglet *Thèmes*.

### Correctifs
- **Synchronisation audio Creator / Audience & Mélangeur Windows** : en mode **CREATOR**, les encodeurs synchronisent désormais le DSP interne (`0..7`) et le Mélangeur audio de Windows sur la même valeur (supprimant tout retour en arrière), tandis que le mode **AUDIENCE** pilote indépendamment le bus DSP secondaire (`8..15`) sans perturber Windows.
- **CI Multi-OS** : SHA-256 portable C++20 sous Linux/macOS, garde WASAPI dans les tests unitaires et build macOS sur tags de release.

---

## [v1.0.3] — Authentification OAuth 1 clic & Correctifs multi-OS

### Nouveautés
- **Moteur natif OAuth 2.0 en 1 clic (`OAuthClient`)** : serveur loopback local éphémère (`127.0.0.1`) + protocole IPC local + relais **Cloudflare Worker** (`oauth-worker/`), avec bouton de connexion 1 clic et gestion automatique des jetons dans le modal de configuration.

### Correctifs
- **Stabilité IPC JSON** : lecture tolérante aux champs `null` dans les réponses IPC et protection d'exception sur le thread OAuth asynchrone.
- **Compilation Linux / macOS (`libusb-1.0`)** : correction des en-têtes et des handles internes du backend `libusb`.

---

## [v1.0.2] — Correctif affichage fenêtre au réveil du System Tray

### Correctifs
- **Réveil depuis le System Tray (`--minimized`)** : appel explicite de `put_IsVisible(TRUE/FALSE)` et `NotifyParentWindowPositionChanged()` sur `ICoreWebView2Controller` lors de la création et à chaque affichage/masquage de la fenêtre, corrigeant l'écran vide à la première ouverture après un démarrage réduit avec Windows.

---

## [v1.0.1] — Correctif Démarrage automatique Windows

### Correctifs
- **Démarrage avec Windows (`HKCU\...\Run`)** : au lancement, OpenStreamControl synchronise automatiquement `config_.general.startWithOs` avec l'état réel du Registre Windows afin de préserver l'entrée créée par l'installeur lors des sauvegardes de configuration suivantes.

---

## [v1.0.0] — Première version stable complète (Hercules Stream 200 XLR)

### Fonctionnalités stables incluses
- **Contrôleur 100 % USB Natif Pur (zéro SDK propriétaire)** : prise en charge complète du **Hercules Stream 200 XLR** sous Windows (WinUSB), Linux (`libusb-1.0` + GTK3) et macOS (`libusb-1.0` + Cocoa).
- **Audio Double Bus Creator / Audience & Sorties physiques** :
  - Mixeurs matériels indépendants **Creator** (`canaux 0..7`) et **Audience** (`canaux 8..15`), vu-mètres doubles (`C`/`A`) et routing d'applications Windows (WASAPI).
  - Commutation matérielle exacte du bus casque (**bit 2 = `0x04`**) synchronisée avec le bouton physique **CREATOR / AUDIENCE** (lecture stricte bit 0 de `raw[85]`), les 17 LEDs, l'écran LCD et les encodeurs.
  - Routage **Line-Out** indépendant sur 4 sources (`Audience`, `Creator`, `Micro XLR`, `Line-In`) + mute matériel dédié (`ch 21`).
- **Rack DSP Micro XLR complet** : Gain préampli, Noise Gate, Égaliseur paramétrique 6 bandes interactif avec spectre micro temps réel, Compresseur, Limiteur, presets micro personnalisés et assistant de calibration guidé.
- **Écran LCD 480×272 Blend2D & Ergonomie** : grille `4×3` multi-pages et multi-thèmes, multigestes boutons (court / long / double clic), sensibilité et zone morte encodeurs, télémétrie système (CPU/RAM/GPU/Réseau), horloge, chronomètre, barre des tâches (Tray), autostart Windows et mises à jour HTTPS GitHub.
- **Écosystème ouvert** : moteur de plugins **JSON-RPC 2.0** (démarrage paresseux à 0 Mo RAM en veille), SDK C++20 header-only (`sdk/cpp/osc_plugin_sdk.hpp`), Boutique GitHub intégrée (plugins & thèmes vérifiés SHA-256) et guides de configuration complets (`docs/plugins/`).
- **Packaging & CI/CD 3 OS** : installeur Windows Inno Setup 6, AppImage Linux, DMG macOS et workflow GitHub Actions multiplateforme.

---

## Historique des versions de développement (pré-1.0)

- **`v0.4.0`** : Moteur de plugins JSON-RPC 2.0, SDK C++20 header-only, 8 plugins natifs initiaux et Boutique GitHub.
- **`v0.3.0`** : Application Desktop Win32/WebView2, Rack DSP XLR paramétrique, mixeur double bus, routing Windows, télémétrie et optimisations zéro-allocation.
- **`v0.2.0`** : Moteur Core, compositeur LCD Blend2D `4×3` et intégration WASAPI Windows.
- **`v0.1.0`** : Socle `libhsm_usb` C++20 WinUSB pur (LCD 480×272, 17 LEDs, encodeurs et multigestes).
