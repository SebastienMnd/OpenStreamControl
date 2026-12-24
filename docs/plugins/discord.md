# Configuration du plugin Discord

Le plugin **Discord** (`com.osc.discord`) propose **3 niveaux d'intégration** indépendants :
1. **Local RPC IPC** *(recommandé)* : pilotage direct du micro/sourdine et affichage des **membres du salon vocal (`2×2`)** sans passer par des raccourcis.
2. **Webhook Discord** : envoi d'annonces (ex. lancement de live) en un clic dans un salon texte.
3. **Mode raccourcis de secours** : fonctionne sans aucune clé API via des raccourcis clavier Discord.

---

## 1. Configurer Discord Local RPC IPC (Mute réel & Membres du salon vocal)

1. Rendez-vous sur le [**Discord Developer Portal**](https://discord.com/developers/applications) et connectez-vous.
2. Cliquez sur **New Application** (en haut à droite), donnez un nom (ex. `OpenStreamControl`) et validez.
3. Dans le menu de gauche, ouvrez **OAuth2** :
   - Copiez votre **Client ID** (Application ID).
   - Cliquez sur **Reset Secret** pour générer et copier votre **Client Secret**.
   - Dans la section **Redirects**, cliquez sur **Add Redirect**, ajoutez :
     ```text
     http://127.0.0.1
     ```
     puis cliquez sur **Save Changes**.
4. Dans **OpenStreamControl**, cliquez sur **`⚙`** à droite de **Discord** et renseignez :
   - **Discord App Client ID (RPC IPC)**
   - **Discord App Client Secret (RPC IPC)**
5. Cliquez sur **Enregistrer**.
6. Assurez-vous que l'application desktop **Discord** est ouverte : une pop-up d'autorisation apparaîtra dans Discord la première fois — cliquez sur **Autoriser** (*Authorize*). Le jeton est ensuite sauvegardé localement.

---

## 2. Configurer une Annonce Webhook Discord

1. Dans Discord, faites clic droit sur le salon texte où vous souhaitez publier vos annonces → **Modifier le salon**.
2. Allez dans **Intégrations → Webhooks → Nouveau Webhook**.
3. Donnez-lui un nom et cliquez sur **Copier l'URL du Webhook** (format `https://discord.com/api/webhooks/...`).
4. Collez cette URL dans **URL Webhook Discord** des paramètres globaux **`⚙`** du plugin Discord dans OpenStreamControl.

---

## 3. Mode sans RPC (raccourcis clavier de secours)

Si vous ne renseignez pas de `Client ID` / `Client Secret`, les actions **Mute / Unmute Discord** et **Sourdine Discord** envoient automatiquement le raccourci clavier configuré (`Ctrl+Shift+M` et `Ctrl+Shift+D` par défaut). Pensez simplement à définir les mêmes raccourcis dans *Discord → Paramètres → Raccourcis clavier*.

---

## 4. Actions et Widgets disponibles

| Type | Nom | Prérequis |
| --- | --- | --- |
| **Action** | **Mute / Unmute Discord** | RPC IPC (ou raccourci clavier de secours) |
| **Action** | **Sourdine Discord** | RPC IPC (ou raccourci clavier de secours) |
| **Action** | **Annonce Webhook Discord** | `URL Webhook Discord` |
| **Widget (`1×1`)** | **État Vocal Discord** | Synchronisé en direct via RPC IPC |
| **Widget (`2×2` min)** | **Membres Salon Vocal Discord** | `Client ID` + `Client Secret` (RPC IPC) |
