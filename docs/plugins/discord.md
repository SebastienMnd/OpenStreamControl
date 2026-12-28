# Configuration du plugin Discord

Le plugin **Discord** (`com.osc.discord`) propose **3 niveaux d'intégration** indépendants :
1. **Connexion OAuth en 1 clic (Local RPC IPC)** *(recommandé)* : pilotage direct du micro/sourdine et affichage des **membres du salon vocal (`2×2`)** sans aucune clé API à copier.
2. **Webhook Discord** : envoi d'annonces (ex. lancement de live) en un clic dans un salon texte.
3. **Mode raccourcis de secours** : fonctionne sans connexion OAuth via des raccourcis clavier Discord.

---

## 1. Connexion en 1 clic (recommandé — comme Elgato Stream Deck)

1. Assurez-vous que l'application desktop **Discord** est ouverte.
2. Dans **OpenStreamControl**, cliquez sur **`⚙`** à droite de la catégorie **Discord**.
3. Cliquez sur le bouton **Connecter avec Discord**.
4. Une fenêtre d'autorisation s'ouvre directement dans Discord — cliquez sur **Autoriser** (*Authorize*).
5. C'est terminé ! OpenStreamControl récupère et stocke automatiquement le jeton OAuth (renouvelé automatiquement en arrière-plan via le Worker OAuth Cloudflare).

---

## 2. Configurer une Annonce Webhook Discord

1. Dans Discord, faites clic droit sur le salon texte où vous souhaitez publier vos annonces → **Modifier le salon**.
2. Allez dans **Intégrations → Webhooks → Nouveau Webhook**.
3. Donnez-lui un nom et cliquez sur **Copier l'URL du Webhook** (format `https://discord.com/api/webhooks/...`).
4. Collez cette URL dans **URL Webhook Discord** des paramètres globaux **`⚙`** du plugin Discord dans OpenStreamControl.

---

## 3. Mode sans RPC (raccourcis clavier de secours)

Si vous ne connectez pas Discord en OAuth, les actions **Mute / Unmute Discord** et **Sourdine Discord** envoient automatiquement le raccourci clavier configuré (`Ctrl+Shift+M` et `Ctrl+Shift+D` par défaut). Définissez les mêmes raccourcis dans *Discord → Paramètres → Raccourcis clavier*.

---

## 4. Configuration avancée (auto-hébergement / clés personnelles)

Si vous préférez utiliser votre propre application Discord ou votre propre Worker Cloudflare (voir [`oauth-worker/README.md`](../../oauth-worker/README.md)) :

1. Ouvrez **`⚙`** à droite de **Discord** puis dépliez **Configuration avancée (clés API manuelles / Worker personnalisé)**.
2. Vous pouvez au choix :
   - Indiquer l'URL de votre propre Worker OAuth dans **URL Worker OAuth**, puis cliquer sur **Connecter avec Discord** ; **ou**
   - Renseigner manuellement votre **Client ID** et **Client Secret** depuis le [**Discord Developer Portal**](https://discord.com/developers/applications) (avec `http://127.0.0.1` dans *OAuth2 → Redirects*).

---

## 5. Actions et Widgets disponibles

| Type | Nom | Prérequis |
| --- | --- | --- |
| **Action** | **Mute / Unmute Discord** | Connexion Discord (ou raccourci clavier de secours) |
| **Action** | **Sourdine Discord** | Connexion Discord (ou raccourci clavier de secours) |
| **Action** | **Annonce Webhook Discord** | `URL Webhook Discord` |
| **Widget (`1×1`)** | **État Vocal Discord** | Synchronisé en direct via RPC IPC |
| **Widget (`2×2` min)** | **Membres Salon Vocal Discord** | Connexion Discord (RPC IPC) |
