# Configuration du plugin Spotify

Le plugin **Spotify** (`com.osc.spotify`) propose deux modes de fonctionnement :
- **Sans connexion** : l'action **Contrôle Spotify** (`Play/Pause`, `Suivant`, `Précédent`) fonctionne immédiatement en utilisant les touches média natives de Windows.
- **Connexion OAuth en 1 clic** *(compte Spotify Premium requis pour le contrôle API)* : débloque le **Volume Spotify sur encodeur**, l'action **Liker le titre** et le widget LCD **Piste Spotify en cours** avec barre de progression et renouvellement automatique du jeton.

---

## 1. Connexion en 1 clic (recommandé)

1. Dans **OpenStreamControl**, cliquez sur **`⚙`** à droite de la catégorie **Spotify**.
2. Cliquez sur **Connecter avec Spotify**.
3. Votre navigateur s'ouvre sur la page officielle d'autorisation Spotify — cliquez sur **Accepter**.
4. OpenStreamControl récupère automatiquement votre **Access Token** et votre **Refresh Token** : lorsque le jeton expire au bout d'1 heure, le plugin le renouvelle automatiquement en arrière-plan sans aucune action de votre part.

---

## 2. Configuration avancée (auto-hébergement / clés personnelles)

Si vous souhaitez utiliser votre propre Worker OAuth Cloudflare (voir [`oauth-worker/README.md`](../../oauth-worker/README.md)) ou un token manuel :

1. Ouvrez **`⚙`** à droite de **Spotify** puis dépliez **Configuration avancée (clés API manuelles / Worker personnalisé)**.
2. Vous pouvez :
   - Indiquer l'URL de votre propre Worker OAuth dans **URL Worker OAuth**, puis cliquer sur **Connecter avec Spotify** ; **ou**
   - Coller un **Spotify OAuth Access Token** manuel (scopes `user-read-playback-state`, `user-modify-playback-state`, `user-library-modify`) créé depuis le [**Spotify Developer Dashboard**](https://developer.spotify.com/dashboard).

---

## 3. Actions et Widgets disponibles

| Type | Nom | Prérequis |
| --- | --- | --- |
| **Action (Bouton)** | **Contrôle Spotify** (`play_pause`, `next`, `previous`, `like_track`) | Aucun pour lecture/pistes · Connexion Spotify pour `like_track` |
| **Action (Encodeur)** | **Volume Spotify (Encodeur)** *(clic = Play/Pause)* | Connexion Spotify |
| **Widget (`2×1`)** | **Piste Spotify en cours** | Connexion Spotify |
