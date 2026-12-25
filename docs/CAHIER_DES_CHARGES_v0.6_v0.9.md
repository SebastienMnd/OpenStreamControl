# Cahier des Charges — OpenStreamControl (v0.6.0 → v0.9.0)

> **Périmètre strict :** Application desktop open-source **C++20 / 100 % USB Natif Pur** (zéro SDK propriétaire), conçue **exclusivement pour le Hercules Stream 200 XLR** (`VID_06F8&PID_E054`).
> **Distribution des nouveaux plugins :** Les **8 plugins essentiels** restent pré-installés dans l'installeur ; tous les nouveaux plugins spécialisés (HID/MIDI, Télémétrie jeux, Domotique, Éclairages, Homelab) sont distribués via la **Boutique GitHub intégrée** (installation en 1 clic, vérification SHA-256, démarrage paresseux à 0 Mo RAM en veille).

---

## Vue d'ensemble des Jalons

| Jalon | Version cible | Contenu principal | Sous-étapes à valider |
| --- | --- | --- | --- |
| **Jalon 1** | `v0.6.0` | Profils + Auto-Switch, Soundboard Double Bus, Export/Import & LCD Custom, CI Boutique | `6.1`, `6.2`, `6.3`, `6.4` |
| **Jalon 2** | `v0.7.0` | Button-Box HID virtuel (`vJoy`) & Contrôleur MIDI virtuel | `7.1`, `7.2` |
| **Jalon 3** | `v0.8.0` | Télémétrie 100 % native : SimRacing, FlightSim/SpaceSim, FPS Compétitif | `8.1`, `8.2`, `8.3` |
| **Jalon 4** | `v0.9.0` | Home Assistant natif, Éclairages studio, Streaming avancé, Homelab étendu | `9.1`, `9.2`, `9.3`, `9.4` |

---

# JALON 1 (`v0.6.0`) — Cœur du logiciel (Socle universel)

## Étape 6.1 — Profils multiples & Auto-Switch par application active
- **UI** : sélecteur de profil (créer, renommer, dupliquer, supprimer), règles d'association par `.exe` (ex. `obs64.exe`, `acs.exe`, `Resolve.exe`), profil par défaut, verrouillage Auto-Switch, action `Changer de profil` et widget `Profil actif` (`1×1`).
- **Technique** : `config.json` (`schemaVersion: 2`, migration automatique), détection fenêtre active (`GetForegroundWindow` / `QueryFullProcessImageNameW` sur Windows, hooks POSIX sur Linux/macOS).
- **Validation** : bascule automatique < 300 ms à l'ouverture d'une app configurée et retour sur le profil par défaut.

## Étape 6.2 — Soundboard intégrée (Double Bus Creator / Audience)
- **UI** : actions `Jouer un son` (`.wav`/`.mp3`/`.ogg`/`.flac`, bus cible `Creator` / `Audience` / `Les deux`, mode Superposer/Redémarrer/Toggle, volume individuel), `Tout arrêter` (*Stop All*), et encodeur `Volume général Soundboard`.
- **Technique** : moteur audio natif header-only (`miniaudio.h`), zéro dépendance externe, routage vers les bus matériels Creator (`0..7`) et Audience (`8..15`).
- **Validation** : latence < 20 ms, routage indépendant Creator/Audience vérifié, *Stop All* immédiat.

## Étape 6.3 — Export / Import (`.oscprofile`) & Personnalisation LCD
- **UI** : export/import en 1 clic d'un profil (avec détection des plugins manquants → lien Boutique), icônes personnalisées par tile (`.png`/`.jpg`/`.svg`), fond d'écran LCD personnalisé avec opacité réglable.
- **Technique** : décodage natif **Blend2D** + cache RAM pour maintenir le rendu LCD zéro-allocation.
- **Validation** : export/suppression/ré-import à l'identique + rendu net sur le LCD `480×272`.

## Étape 6.4 — Pipeline Boutique GitHub automatisé (CI/CD Plugins)
- **UI** : filtres par catégorie dans la Boutique (*Tous*, *Streaming*, *Simulation & HID*, *Création & MIDI*, *Domotique & Homelab*), installation/mise à jour/désinstallation en 1 clic.
- **Technique** : packaging `.zip` + `SHA-256` automatique dans GitHub Actions et publication dans `store/plugins_catalog.json`.
- **Validation** : installation 1 clic vérifiée par SHA-256 sans redémarrage.

---

# JALON 2 (`v0.7.0`) — Périphériques Virtuels (HID & MIDI)

## Étape 7.1 — Plugin Button-Box HID virtuel (`com.osc.vjoy`)
- Jusqu'à **32 boutons joystick** (Pulse / Toggle) + **4 axes analogiques** (encodeurs `X/Y/Z/RX` ou boutons `+/-` SimRacing) + widget LCD `1×1`.
- Chargement dynamique de `vJoyInterface.dll` (détection automatique du pilote + guide d'installation).
- **Validation** : boutons et axes visibles en direct dans `joy.cpl` et mappables en jeu.

## Étape 7.2 — Plugin Contrôleur MIDI virtuel (`com.osc.midi`)
- **Encodeurs** : `MIDI CC` absolu (`0–127`) ou relatif (DaVinci, Premiere, Lightroom, DAW).
- **Boutons** : `MIDI Note On/Off` (Pulse / Toggle) et `Program Change` + widget LCD jauge `0–127`.
- API native Windows **WinMM** (`winmm.lib`) + guide `loopMIDI`.
- **Validation** : envoi CC et Note vérifié en direct.

---

# JALON 3 (`v0.8.0`) — Télémétrie Jeux 100 % Native

## Étape 8.1 — Plugin SimRacing Natif (`com.osc.simracing`)
- **Protocoles** : mémoire partagée native (**Assetto Corsa / ACC**, **ETS2 / ATS**) + UDP (**F1**, **Forza**).
- **Widgets LCD** : Tableau de bord (`2×2` : rapport, vitesse, barre RPM), Carburant (`1×1`), Chrono/Tours (`2×1`), Pneus & Freins (`2×1`).

## Étape 8.2 — Plugin FlightSim & SpaceSim (`com.osc.flightsim`)
- **Protocoles** : **MSFS** (`SimConnect.dll` dynamique), **Elite Dangerous** (`Status.json`), **DCS World** (UDP `Export.lua`).
- **Widgets LCD** : Instruments (`2×1` : Altitude, Vitesse, Cap), État Appareil/Vaisseau (`2×1`).

## Étape 8.3 — Plugin FPS & Compétitif (`com.osc.gamehud`)
- **Protocoles** : **CS2** (serveur HTTP GSI local + `.cfg` auto) et **League of Legends** (Live Client Data API `https://127.0.0.1:2999`).
- **Widgets LCD** : CS2 HUD (`2×1` : PV/Armure, Munitions, K/D/A, Timer C4) et LoL HUD (`2×1` : K/D/A, CS, Or, Timer).

---

# JALON 4 (`v0.9.0`) — Domotique, Éclairages, Streaming Avancé & Homelab

## Étape 9.1 — Plugin Home Assistant Natif (`com.osc.homeassistant`)
- WebSocket API natif (URL + Long-Lived Token) : Toggle/On/Off entités, variateur lumières/volume aux encodeurs, widgets capteurs & états temps réel.

## Étape 9.2 — Plugin Éclairages Studio (`com.osc.lights`)
- **Elgato Key Light** (HTTP local), **Philips Hue** (Bridge API), **Govee** (LAN UDP) : luminosité & Kelvin aux encodeurs, presets boutons, widget `1×1`.

## Étape 9.3 — Plugins Streaming Avancé
- **YouTube Live** (`com.osc.youtube`, tchat `2×2` + viewers), **Streamer.bot** (`com.osc.streamerbot`, WebSocket local), **VTube Studio** (`com.osc.vtubestudio`, WebSocket local).

## Étape 9.4 — Plugins Homelab étendu
- **Docker / Portainer** (`com.osc.docker`), **Pi-hole / AdGuard Home** (`com.osc.pihole`, stats + pause 5 min), **TrueNAS** (`com.osc.truenas`, santé pools ZFS & températures disques).
