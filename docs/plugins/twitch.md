# Configuration du plugin Twitch

Le plugin **Twitch** (`com.osc.twitch`) fonctionne sur **2 niveaux** :
- **Tchat Twitch en direct (`2×2`)** : **aucune clé API ni OAuth requise** — il suffit d'indiquer un nom de chaîne !
- **Actions & Statistiques API Helix** (Viewers, Followers, Clip, Marqueur VOD, Pub) : nécessite un `Client-ID`, un `OAuth Access Token` et votre `Broadcaster ID`.

---

## 1. Afficher le Tchat Twitch en direct (sans OAuth — 10 secondes)

1. Cliquez sur **`⚙`** à droite de la catégorie **Twitch** dans OpenStreamControl.
2. Remplissez uniquement **Nom de chaîne Twitch** (ex. `votre_pseudo` en minuscules, sans `@` ni URL).
3. Cliquez sur **Enregistrer**.
4. Dans l'onglet **AFFICHAGE**, glissez le widget **Tchat Twitch en direct** sur une zone d'au moins **`2×2`** sur la grille LCD. Les messages s'affichent immédiatement en temps réel via IRC WebSocket anonyme.

---

## 2. Configurer l'API Twitch Helix (Viewers, Followers, Clips, Marqueurs, Pubs)

### Étape A — Obtenir votre `Client-ID`
1. Rendez-vous sur la [**Twitch Developer Console**](https://dev.twitch.tv/console/apps) et connectez-vous.
2. Cliquez sur **Enregistrer votre application** (*Register Your Application*) :
   - **Nom** : `OpenStreamControl` (ou un nom unique)
   - **URL de redirection OAuth** : `http://localhost`
   - **Catégorie** : `Application Integration`
3. Cliquez sur **Créer**, puis sur **Gérer** (*Manage*) et copiez votre **ID client (`Client-ID`)**.

### Étape B — Générer un `OAuth Access Token`
Générez un token utilisateur (*User Access Token*) avec les permissions (**scopes**) suivantes :
- `channel:manage:broadcast` *(marqueurs de stream)*
- `clips:edit` *(création de clips)*
- `channel:edit:commercial` *(lancement de pubs)*
- `moderator:read:followers` *(compteur de followers)*

Vous pouvez le générer en ouvrant cette URL dans votre navigateur (remplacez `VOTRE_CLIENT_ID`) :
```text
https://id.twitch.tv/oauth2/authorize?response_type=token&client_id=VOTRE_CLIENT_ID&redirect_uri=http://localhost&scope=channel:manage:broadcast+clips:edit+channel:edit:commercial+moderator:read:followers
```
Après avoir cliqué sur **Autoriser**, récupérez la valeur après `access_token=` dans la barre d'adresse du navigateur (sans le préfixe `oauth:`).

### Étape C — Trouver votre `Broadcaster ID`
Votre `Broadcaster ID` est l'identifiant numérique de votre chaîne (ex. `123456789`). Vous pouvez l'obtenir en une commande PowerShell avec votre `Client-ID` et votre `Access Token` :
```powershell
Invoke-RestMethod -Uri "https://api.twitch.tv/helix/users?login=VOTRE_CHAINE" `
  -Headers @{ "Client-ID" = "VOTRE_CLIENT_ID"; "Authorization" = "Bearer VOTRE_ACCESS_TOKEN" } |
  Select-Object -ExpandProperty data | Select-Object id, login
```

### Étape D — Renseigner dans OpenStreamControl
Ouvrez **`⚙`** à droite de **Twitch** et collez :
- **Nom de chaîne Twitch**
- **Twitch Client-ID**
- **OAuth Access Token**
- **Broadcaster ID**

---

## 3. Actions et Widgets disponibles

| Type | Nom | Prérequis |
| --- | --- | --- |
| **Widget (`2×2` min)** | **Tchat Twitch en direct** | `Nom de chaîne` uniquement |
| **Widget (`2×1`)** | **Viewers & Live Twitch** | `Client-ID` + `Access Token` + `Nom de chaîne` |
| **Widget (`1×1`)** | **Followers Twitch** | `Client-ID` + `Access Token` + `Broadcaster ID` |
| **Action** | **Créer un marqueur de stream** | `Client-ID` + `Access Token` + `Broadcaster ID` |
| **Action** | **Créer un Clip Twitch** | `Client-ID` + `Access Token` + `Broadcaster ID` |
| **Action** | **Lancer une pub Twitch** (30s–180s) | `Client-ID` + `Access Token` + `Broadcaster ID` |
