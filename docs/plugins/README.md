# Guides de configuration des Plugins Natifs

OpenStreamControl embarque **8 plugins natifs C++20** prêts à l'emploi (aucun runtime externe requis).

## Comment configurer un plugin ?

1. Dans le panneau de gauche d'OpenStreamControl (onglet **ACTION** ou **AFFICHAGE**), repérez la catégorie du plugin souhaité (ex. **OBS Studio**, **Discord**, **Twitch**…).
2. Cliquez sur l'icône d'engrenage **`⚙`** située à droite du nom du plugin pour ouvrir sa fenêtre de **paramètres globaux** (hôte, clés API, tokens OAuth, webhooks…).
3. Cliquez sur **Enregistrer** : les actions et widgets qui nécessitaient ces paramètres (signalés par un cadenas 🔒) se déverrouillent immédiatement.
4. Glissez-déposez ensuite vos actions sur les boutons/encodeurs ou vos widgets sur la grille LCD `4×3`.

> **Démarrage paresseux (Lazy-Start) :** Un plugin ne consomme **0 Mo de RAM** tant qu'aucune de ses actions ou aucun de ses widgets n'est placé sur une page.

---

## Guides disponibles

| Plugin | Prérequis principal | Guide détaillé |
| --- | --- | --- |
| **OBS Studio** | Serveur WebSocket v5 intégré à OBS (port `4455`) | [obs-studio.md](obs-studio.md) |
| **Discord** | Discord Developer Portal (RPC IPC) et/ou URL Webhook | [discord.md](discord.md) |
| **Twitch** | Nom de chaîne (tchat live sans OAuth) · API Helix (OAuth) | [twitch.md](twitch.md) |
| **Spotify** | Sans token (touches média) · Token OAuth (volume & titre) | [spotify.md](spotify.md) |
| **Proxmox VE** | URL `https://<ip>:8006` + `PVEAPIToken` | [proxmox.md](proxmox.md) |
| **Uptime Kuma** | URL Uptime Kuma + Slug de *Status Page* | [uptime-kuma.md](uptime-kuma.md) |
| **Météo Live** | Aucune clé API (Open-Meteo gratuit) | [weather-webhook.md](weather-webhook.md#météo-live) |
| **Webhook / HTTP** | URL cible + en-tête `Authorization` optionnel | [weather-webhook.md](weather-webhook.md#webhook--http) |

---

## Installer un plugin tiers manuellement

Vous pouvez également installer un plugin sans passer par la boutique GitHub :
1. Copiez le dossier du plugin (contenant `manifest.json` et son exécutable) dans :
   - **Windows** : `%APPDATA%\OpenStreamControl\plugins\<id-du-plugin>\`
   - **Linux** : `~/.config/OpenStreamControl/plugins/<id-du-plugin>/`
   - **macOS** : `~/Library/Application Support/OpenStreamControl/plugins/<id-du-plugin>/`
2. Ouvrez **Paramètres → Plugins** et cliquez sur **Recharger** (ou redémarrez l'application).
