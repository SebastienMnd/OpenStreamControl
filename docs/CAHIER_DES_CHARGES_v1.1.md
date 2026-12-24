# Cahier des Charges — OpenStreamControl (v1.0.0 → v1.1.0 & Plugins indépendants)

> **Statut actuel (`v1.0.0`) :** OpenStreamControl est **complet et fonctionnel en l'état** (C++20 / 100 % USB Natif Pur, exclusivement pour le **Hercules Stream 200 XLR**, Windows / Linux / macOS).
> **Séparation Cœur / Plugins :** Les plugins sont des **projets indépendants** avec leur propre cycle de versionnement dans la **Boutique GitHub**. Ils ne figurent plus dans les notes de version du cœur d'OpenStreamControl.

---

# PARTIE A — Évolutions du cœur d'OpenStreamControl (`v1.1.0`)

## Étape 1.1 — Profils multiples & Auto-Switch par application active
- **UI** : sélecteur de profil (créer, renommer, dupliquer, supprimer), règles d'association par `.exe`, profil par défaut, verrouillage Auto-Switch, action `Changer de profil` et widget `Profil actif` (`1×1`).
- **Technique** : `config.json` (`schemaVersion: 2`, migration automatique de `v1.0.0`), surveillance légère de la fenêtre active (`GetForegroundWindow` / `QueryFullProcessImageNameW` sous Windows, hooks POSIX sous Linux/macOS).
- **Validation** : bascule automatique < 300 ms à l'ouverture d'un `.exe` configuré et retour sur le profil par défaut.

## Étape 1.2 — Soundboard intégrée (Double Bus Creator / Audience)
- **UI** : actions `Jouer un son` (`.wav`/`.mp3`/`.ogg`/`.flac`, bus cible `Creator` / `Audience` / `Les deux`, mode Superposer/Redémarrer/Toggle, volume individuel), `Tout arrêter` (*Stop All*), encodeur `Volume général Soundboard`.
- **Technique** : moteur audio natif C++20 header-only (`miniaudio.h`), zéro dépendance externe, routage vers les bus matériels Creator (`0..7`) et Audience (`8..15`).
- **Validation** : latence < 20 ms, routage indépendant Creator/Audience vérifié, *Stop All* immédiat.

## Étape 1.3 — Export / Import (`.oscprofile`) & Personnalisation LCD
- **UI** : export/import en 1 clic d'un profil (détection des plugins manquants → lien Boutique), icônes personnalisées par tile (`.png`/`.jpg`/`.svg`), fond d'écran LCD personnalisé avec opacité réglable.
- **Technique** : décodage natif **Blend2D** + cache RAM zéro-allocation.
- **Validation** : export/suppression/ré-import à l'identique + rendu net sur le LCD `480×272`.

## Étape 1.4 — Pipeline Boutique GitHub automatisé
- **UI** : filtres par catégorie (*Tous*, *Streaming*, *Simulation & HID*, *Création & MIDI*, *Domotique & Homelab*), installation/mise à jour/désinstallation en 1 clic sans redémarrage.
- **Technique** : packaging `.zip` + `SHA-256` automatique et publication dans `store/plugins_catalog.json`.
- **Validation** : installation 1 clic vérifiée par SHA-256.

---

# PARTIE B — Projets Plugins indépendants (Boutique GitHub)

> Chaque plugin est un **projet autonome C++20** basé sur `sdk/cpp/osc_plugin_sdk.hpp`, avec son propre versionnement (`v1.0.0`), sa propre documentation et une distribution à la demande via la Boutique GitHub (hors notes de version du cœur logiciel).

## Pack 1 — Périphériques Virtuels (HID & MIDI)
- **P1.1 — Button-Box HID virtuel (`com.osc.vjoy`)** : 32 boutons joystick (Pulse/Toggle) + 4 axes analogiques (`X/Y/Z/RX` ou `+/-` sur encodeurs) + widget LCD `1×1`, chargement dynamique `vJoyInterface.dll`.
- **P1.2 — Contrôleur MIDI virtuel (`com.osc.midi`)** : `MIDI CC` absolu/relatif sur encodeurs, `Note On/Off` et `Program Change` sur boutons, jauge LCD `0–127`, API native WinMM (`loopMIDI`).

## Pack 2 — Télémétrie Jeux 100 % Native
- **P2.1 — SimRacing Natif (`com.osc.simracing`)** : mémoire partagée (**Assetto Corsa / ACC**, **ETS2 / ATS**) + UDP (**F1**, **Forza**) ; widgets Tableau de bord `2×2`, Carburant `1×1`, Chrono/Tours `2×1`, Pneus/Freins `2×1`.
- **P2.2 — FlightSim & SpaceSim (`com.osc.flightsim`)** : **MSFS** (`SimConnect.dll`), **Elite Dangerous** (`Status.json`), **DCS World** (UDP) ; widgets Instruments `2×1` et État Appareil/Vaisseau `2×1`.
- **P2.3 — FPS & Compétitif (`com.osc.gamehud`)** : **CS2** (HTTP GSI local) et **League of Legends** (Live Client Data API) ; widgets HUD `2×1`.

## Pack 3 — Domotique, Éclairages, Streaming Avancé & Homelab
- **P3.1 — Home Assistant Natif (`com.osc.homeassistant`)** : WebSocket API natif, Toggle/On/Off, variateur aux encodeurs, widgets capteurs & états.
- **P3.2 — Éclairages Studio (`com.osc.lights`)** : **Elgato Key Light**, **Philips Hue**, **Govee LAN** — luminosité & Kelvin aux encodeurs.
- **P3.3 — Streaming Avancé** : **YouTube Live** (`com.osc.youtube`, tchat `2×2`), **Streamer.bot** (`com.osc.streamerbot`), **VTube Studio** (`com.osc.vtubestudio`).
- **P3.4 — Homelab étendu** : **Docker / Portainer** (`com.osc.docker`), **Pi-hole / AdGuard Home** (`com.osc.pihole`), **TrueNAS** (`com.osc.truenas`).
