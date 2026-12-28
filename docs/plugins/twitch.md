# Configuration du plugin Twitch

Le plugin **Twitch** (`com.osc.twitch`) fonctionne sur **2 niveaux** :
- **Tchat Twitch en direct (`2×2`)** : **aucune connexion requise** — il suffit d'indiquer un nom de chaîne !
- **Actions & Statistiques API Helix** (Viewers, Followers, Clip, Marqueur VOD, Pub) : débloquées automatiquement via le bouton **Connecter avec Twitch** en 1 clic.

---

## 1. Connexion en 1 clic (recommandé)

1. Dans **OpenStreamControl**, cliquez sur **`⚙`** à droite de la catégorie **Twitch**.
2. Cliquez sur **Connecter avec Twitch**.
3. Votre navigateur s'ouvre sur la page officielle d'autorisation Twitch — cliquez sur **Autoriser**.
4. OpenStreamControl récupère automatiquement votre **Access Token**, votre **Refresh Token**, votre **Broadcaster ID** et votre **nom de chaîne**. Le jeton est renouvelé automatiquement en arrière-plan.

---

## 2. Afficher uniquement le Tchat Twitch en direct (sans connexion)

1. Cliquez sur **`⚙`** à droite de la catégorie **Twitch** dans OpenStreamControl.
2. Remplissez uniquement **Nom de chaîne Twitch** (ex. `votre_pseudo` en minuscules, sans `@` ni URL) et cliquez sur **Enregistrer**.
3. Dans l'onglet **AFFICHAGE**, glissez le widget **Tchat Twitch en direct** sur une zone d'au moins **`2×2`** sur la grille LCD.

---

## 3. Configuration avancée (auto-hébergement / clés personnelles)

Si vous souhaitez utiliser votre propre Worker OAuth Cloudflare (voir [`oauth-worker/README.md`](../../oauth-worker/README.md)) ou vos propres clés Twitch Developer :

1. Ouvrez **`⚙`** à droite de **Twitch** puis dépliez **Configuration avancée (clés API manuelles / Worker personnalisé)**.
2. Vous pouvez :
   - Indiquer l'URL de votre propre Worker OAuth dans **URL Worker OAuth**, puis cliquer sur **Connecter avec Twitch** ; **ou**
   - Renseigner manuellement votre `Client-ID`, votre `OAuth Access Token` (scopes `channel:manage:broadcast`, `clips:edit`, `channel:edit:commercial`, `moderator:read:followers`) et votre `Broadcaster ID` depuis la [**Twitch Developer Console**](https://dev.twitch.tv/console/apps).

---

## 4. Actions et Widgets disponibles

| Type | Nom | Prérequis |
| --- | --- | --- |
| **Widget (`2×2` min)** | **Tchat Twitch en direct** | `Nom de chaîne` uniquement |
| **Widget (`2×1`)** | **Viewers & Live Twitch** | Connexion Twitch |
| **Widget (`1×1`)** | **Followers Twitch** | Connexion Twitch |
| **Action** | **Créer un marqueur de stream** | Connexion Twitch |
| **Action** | **Créer un Clip Twitch** | Connexion Twitch |
| **Action** | **Lancer une pub Twitch** (30s–180s) | Connexion Twitch |
