# Configuration du plugin Spotify

Le plugin **Spotify** (`com.osc.spotify`) propose deux modes de fonctionnement :
- **Sans token OAuth** : l'action **Contrôle Spotify** (`Play/Pause`, `Suivant`, `Précédent`) fonctionne immédiatement en utilisant les touches média natives de Windows.
- **Avec `Spotify OAuth Access Token`** *(compte Spotify Premium requis pour le contrôle API)* : débloque le **Volume Spotify sur encodeur**, l'action **Liker le titre** et le widget LCD **Piste Spotify en cours** avec barre de progression.

---

## 1. Créer une application Spotify & obtenir un Access Token

1. Connectez-vous au [**Spotify Developer Dashboard**](https://developer.spotify.com/dashboard).
2. Cliquez sur **Create app** :
   - **App name** : `OpenStreamControl`
   - **Redirect URI** : `http://127.0.0.1:8888/callback`
   - Cochez **Web API** puis cliquez sur **Save**.
3. Ouvrez **Settings** de votre application et notez votre **Client ID**.
4. Générez un token OAuth avec les scopes suivants :
   - `user-read-playback-state` *(affichage piste & progression)*
   - `user-modify-playback-state` *(Play/Pause, Suivant, Précédent, Volume encodeur)*
   - `user-library-modify` *(Liker le titre en cours)*
5. Ouvrez les paramètres globaux **`⚙`** de **Spotify** dans OpenStreamControl, collez le token dans **Spotify OAuth Access Token**, puis cliquez sur **Enregistrer**.

> **Note :** Les tokens d'accès Spotify expirent au bout d'1 heure si vous utilisez un token temporaire. Pour un contrôle de lecture simple sans expiration, utilisez le mode sans token + le widget natif **Média en cours** d'OpenStreamControl.

---

## 2. Actions et Widgets disponibles

| Type | Nom | Prérequis |
| --- | --- | --- |
| **Action (Bouton)** | **Contrôle Spotify** (`play_pause`, `next`, `previous`, `like_track`) | Aucun pour lecture/pistes · Token requis pour `like_track` |
| **Action (Encodeur)** | **Volume Spotify (Encodeur)** *(clic = Play/Pause)* | `Spotify OAuth Access Token` |
| **Widget (`2×1`)** | **Piste Spotify en cours** | `Spotify OAuth Access Token` |
