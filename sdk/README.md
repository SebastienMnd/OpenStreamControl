# OpenStream Control — Documentation Complète du SDK Plugins (v0.4)

Le **SDK OpenStream Control** permet à tout développeur de créer des **actions** (boutons court/long/double-clic et encodeurs rotatifs) et des **affichages LCD temps réel** (écran 480×272 RGB565 du **Hercules Stream 200 XLR**) sans jamais toucher au code interne du logiciel hôte ni au protocole USB.

> **Dogfooding 100 % garanti** : les **8 plugins officiels** livrés avec OpenStream Control (*OBS Studio*, *Discord*, *Twitch*, *Spotify*, *Proxmox VE*, *Uptime Kuma*, *Météo Live*, *Webhook / HTTP*) sont tous développés exclusivement à partir de ce SDK public (`sdk/cpp/osc_plugin_sdk.hpp`).

---

## 1. Architecture & Cycle de Vie

### 1.1 Isolation & Performances
- **Processus enfant isolé** : chaque plugin tourne dans son propre processus enfant relié à `OpenStreamControl.exe` par `stdin` / `stdout` (sans fenêtre console, `CREATE_NO_WINDOW`).
- **Protection anti-orphelins** : chaque processus plugin est attaché à un *Win32 Job Object* (`JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`). Un crash de plugin n'affecte jamais l'audio ni le Stream 200 XLR, et tous les plugins s'arrêtent automatiquement à la fermeture du logiciel.
- **Lazy-Start (0 Mo RAM au repos)** : un plugin installé n'est **jamais lancé** tant qu'il n'est pas utilisé sur au moins un tile LCD, un bouton ou un encodeur.
- **Impact nul sur l'USB** : le flux JSON-RPC reste strictement local au PC ; le lien USB WinUSB vers le Stream 200 XLR conserve son cadenceur binaire dirty-frame à 12 FPS max.

### 1.2 Dossiers de découverte
OpenStream Control scanne automatiquement au démarrage (et lors d'un clic sur *Recharger*) :
1. `<dossier-exe>\plugins\<plugin-id>\manifest.json` — plugins officiels embarqués.
2. `%APPDATA%\OpenStreamControl\plugins\<plugin-id>\manifest.json` — plugins utilisateur et plugins installés depuis la boutique GitHub.

### 1.3 Runtimes supportés
| `"runtime"` | Exécutable lancé | Recommandation |
| :--- | :--- | :--- |
| **`"native"`** | `<plugin-dir>\<entry>` (`.exe` C++ / Rust / Go) | ⭐ **Recommandé** : zéro dépendance utilisateur, ~160–360 Ko, ~3 Mo RAM, démarrage < 10 ms. |
| `"powershell"` | `powershell.exe -NoProfile -ExecutionPolicy Bypass -File <entry>` | Natif Windows, idéal pour des scripts rapides. |
| `"python"` | `python -u <entry>` | Nécessite Python installé sur le PC (helper fourni dans `sdk/python/osc_sdk.py`). |
| `"node"` | `node <entry>` | Nécessite Node.js installé sur le PC. |

---

## 2. Référence complète de `manifest.json`

```json
{
  "id": "com.monpseudo.monplugin",
  "name": "Mon Plugin",
  "version": "1.0.0",
  "author": "Mon Pseudo",
  "description": "Description concise affichée dans la boutique et le modal paramètres.",
  "icon": "MP",
  "runtime": "native",
  "entry": "osc-plugin-monplugin.exe",
  "settings": [
    {
      "key": "apiKey",
      "label": "Clé API",
      "type": "password",
      "default": "",
      "placeholder": "sk_live_..."
    },
    {
      "key": "refreshSec",
      "label": "Rafraîchissement (sec)",
      "type": "number",
      "default": "15"
    }
  ],
  "actions": [
    {
      "id": "do_something",
      "name": "Déclencher action",
      "description": "Info-bulle affichée au survol dans le panneau de gauche.",
      "target": "button",
      "requiresSettings": ["apiKey"],
      "params": [
        { "key": "mode", "label": "Mode", "type": "select", "default": "auto", "options": ["auto", "manuel"] }
      ]
    }
  ],
  "widgets": [
    {
      "id": "live_card",
      "name": "Carte Temps Réel",
      "description": "Info-bulle affichée au survol dans l'onglet Affichage.",
      "minWidth": 1,
      "minHeight": 1,
      "defaultWidth": 2,
      "defaultHeight": 1,
      "requiresSettings": ["apiKey"],
      "params": [
        { "key": "title", "label": "Titre personnalisé", "type": "text", "default": "STATUT" }
      ]
    }
  ]
}
```

### Champs clés
- **`settings`** : paramètres globaux du plugin, configurables dans le **modal dédié** en cliquant sur l'engrenage `⚙️` à droite de la catégorie du plugin. Ils sont persistés dans `%APPDATA%\OpenStreamControl\plugins_state.json` et hérités automatiquement par toutes les actions et widgets.
- **Types de champs supportés (`type`)** : `"text"`, `"password"` (masqué), `"number"`, `"select"` (avec `"options": [...]`).
- **`requiresSettings`** *(tableau de clés)* : verrouille automatiquement 🔒 l'action ou l'affichage dans la palette tant que tous les paramètres globaux listés ne sont pas renseignés. Un clic sur un élément verrouillé ouvre directement le modal `⚙️` du plugin.
- **`minWidth` / `minHeight`** (`1..4` × `1..3`) : impose une taille minimale sur la grille LCD (ex. `2×2` pour le Tchat Twitch ou les Membres Vocaux Discord), appliquée au glisser-déposer et au redimensionnement.
- **`target`** (actions) : `"button"` (appui court / long / double-clic) ou `"encoder"` (rotation `delta` + clic).

---

## 3. Protocole JSON-RPC 2.0 (`stdin` / `stdout` NDJSON)

Chaque message est un objet JSON sur **une seule ligne terminée par `\n`** (UTF-8).

### 3.1 Hôte → Plugin (`stdin`)
| Méthode | Paramètres | Quand est-elle envoyée ? |
| :--- | :--- | :--- |
| **`osc.init`** | `{ pluginId, hostVersion, settings, tiles[] }` | Au lancement du processus plugin. `tiles[]` contient `{ tileUid, widgetId, width, height, params }`. |
| **`osc.config.changed`** | `{ settings, tiles[] }` | À chaque sauvegarde du modal `⚙️` ou modification des tiles de ce plugin. |
| **`osc.action.trigger`** | `{ actionId, gesture, params, settings }` | Lors d'un appui bouton (`gesture`: `"short"`, `"long"`, `"double"`). |
| **`osc.encoder.event`** | `{ actionId, delta, pressed, params, settings }` | Lors d'une rotation (`delta` signé) ou d'un clic (`pressed: true`) sur un encodeur. |
| **`osc.shutdown`** | `{}` | Avant l'arrêt du plugin (laisse ~150 ms pour fermer proprement sockets/threads). |

### 3.2 Plugin → Hôte (`stdout`)
| Méthode | Paramètres | Effet |
| :--- | :--- | :--- |
| **`osc.tile.update`** | `{ tileUid, title, value, subtitle, badge?, accent?, progress?, lines? }` | Met à jour le tile sur le **LCD physique 480×272** et l'**aperçu WebView2** :<br>• `accent`: couleur hex `"#RRGGBB"`<br>• `progress`: `0.0..1.0` pour afficher une barre de progression (`-1` = masquée)<br>• `lines`: tableau de chaînes `["Pseudo: message", ...]` pour un affichage multi-lignes (tchat, liste de membres). |
| **`osc.log`** | `{ level, message }` | Remonte un log (`"info"`, `"warn"`, `"error"`) vers l'hôte (les erreurs apparaissent dans *Paramètres › Plugins*). |

---

## 4. Tutoriel Rapide : Créer un Plugin Natif C++20

Incluez simplement le header unique [`sdk/cpp/osc_plugin_sdk.hpp`](cpp/osc_plugin_sdk.hpp) (nécessite uniquement `nlohmann/json` et les libs système Windows `winhttp`, `bcrypt`, `user32`) :

```cpp
#include "osc_plugin_sdk.hpp"

using namespace osc::sdk;

int main() {
    PluginApp app;
    std::vector<TileBinding> tiles;

    app.onConfig([&](const std::map<std::string, std::string>& settings,
                     const std::vector<TileBinding>& nextTiles) {
        tiles = nextTiles;
        for (const auto& t : tiles) {
            app.updateTile(t.tileUid, "MON PLUGIN", "42", "En ligne", "OK", "#10B981", 0.42f);
        }
    });

    app.onAction([&](const std::string& actionId,
                     const std::string& gesture,
                     const std::map<std::string, std::string>& params) {
        if (actionId == "do_something") {
            auto res = httpRequest("GET", "https://api.example.com/ping");
            app.log("info", "HTTP " + std::to_string(res.statusCode));
        }
    });

    app.run();
    return 0;
}
```

### Fonctions utilitaires incluses dans `osc_plugin_sdk.hpp`
- **`httpRequest(method, url, body, authHeader, timeoutMs, allowInsecureTls, extraHeaders)`** : requêtes HTTP/HTTPS via WinHTTP natif Windows (supporte TLS auto-signé et headers personnalisés).
- **`urlEncode(str)`**, **`base64Encode(data, len)`**, **`sha256Base64(str)`** (via Windows CNG `bcrypt.h`).
- **Héritage automatique des paramètres globaux** : le SDK fusionne automatiquement `settings` dans `params` de chaque tile, bouton et encodeur lorsqu'un paramètre local n'est pas surchargé.

---

## 5. Publication sur la Boutique GitHub OpenStream Control

Pour distribuer un plugin à la communauté :
1. Empaquetez `manifest.json` + votre exécutable autonome `.exe` dans une archive `.zip`.
2. Calculez son empreinte **SHA-256** (`Get-FileHash mon-plugin.zip -Algorithm SHA256`).
3. Publiez l'archive dans une *GitHub Release* et proposez une Pull Request ajoutant votre entrée dans `store/plugins_catalog.json` (ou un thème dans `store/themes_catalog.json`).
4. Les utilisateurs pourront l'installer en **1 clic** depuis *Paramètres › Plugins › GitHub* avec vérification SHA-256 automatique !
