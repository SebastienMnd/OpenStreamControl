# OpenStreamControl OAuth Worker (Cloudflare Workers)

Serveur relais OAuth léger (gratuit sur Cloudflare Workers jusqu'à 100 000 req/jour) permettant une **connexion en 1 clic** sans copier de clés API pour **Discord**, **Twitch** et **Spotify** dans OpenStreamControl (même expérience qu'Elgato Stream Deck).

## Sécurité
- **Aucun secret n'est stocké dans le code source** ni dans le binaire OpenStreamControl : tous les `CLIENT_SECRET` sont chiffrés dans Cloudflare Secrets.
- Les redirections OAuth sont strictement limitées à `http://127.0.0.1:<port>/callback` (`1024..65535`) avec vérification CSRF `state`.
- Aucune donnée utilisateur n'est stockée côté Worker (stateless).

---

## Déploiement en 3 minutes

### 1. Installer les dépendances et se connecter à Cloudflare
```bash
cd oauth-worker
npm install
npx wrangler login
```

### 2. Configurer les Redirect URIs sur chaque portail développeur
Une fois déployé (ex. `https://openstreamcontrol-oauth.<votre-sous-domaine>.workers.dev`) :

| Service | Portail | Redirect URI à ajouter |
| --- | --- | --- |
| **Discord** | https://discord.com/developers/applications → OAuth2 | `http://127.0.0.1` |
| **Twitch** | https://dev.twitch.tv/console/apps | `https://<votre-worker>.workers.dev/twitch/callback` |
| **Spotify** | https://developer.spotify.com/dashboard | `https://<votre-worker>.workers.dev/spotify/callback` |

### 3. Enregistrer les secrets et déployer
```bash
npx wrangler secret put DISCORD_CLIENT_ID
npx wrangler secret put DISCORD_CLIENT_SECRET
npx wrangler secret put TWITCH_CLIENT_ID
npx wrangler secret put TWITCH_CLIENT_SECRET
npx wrangler secret put SPOTIFY_CLIENT_ID
npx wrangler secret put SPOTIFY_CLIENT_SECRET

npm run deploy
```

### 4. Vérifier le Worker
Ouvrez `https://<votre-worker>.workers.dev/health` :
```json
{
  "ok": true,
  "service": "openstreamcontrol-oauth",
  "providers": { "discord": true, "twitch": true, "spotify": true }
}
```
Renseignez ensuite cette URL dans **OpenStreamControl** (ou définissez-la comme `kDefaultOAuthWorkerUrl` dans `include/osc/ipc_bridge.hpp` pour qu'elle soit préconfigurée pour tous les utilisateurs).
