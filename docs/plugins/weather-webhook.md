# Configuration des plugins Météo Live & Webhook / HTTP

---

## Météo Live (`com.osc.weather`)

Le plugin **Météo Live** utilise l'API gratuite [**Open-Meteo**](https://open-meteo.com/) : **aucune clé API ni inscription n'est requise.**

### Configuration
1. Cliquez sur **`⚙`** à droite de **Météo Live**.
2. Saisissez votre **Ville par défaut** (ex. `Paris`, `Lyon`, `Montréal`, `Bruxelles`) et l'intervalle de rafraîchissement en secondes (`600` = 10 min par défaut).
3. Cliquez sur **Enregistrer**.

### Utilisation
- **Widget (`1×1`) — Météo actuelle** : affiche la température, la condition et l'humidité. Vous pouvez aussi saisir une ville spécifique directement dans les paramètres d'un tile pour suivre plusieurs villes simultanément.
- **Action — Actualiser la météo** : force une mise à jour immédiate.

---

## Webhook / HTTP (`com.osc.webhook`)

Le plugin **Webhook / HTTP** permet d'envoyer des requêtes `GET`, `POST` ou `PUT` vers n'importe quel service (Home Assistant, n8n, IFTTT, Discord, scripts locaux…) et d'afficher le dernier code HTTP + latence sur le LCD.

### Configuration globale (`⚙`)
| Paramètre | Exemple | Description |
| --- | --- | --- |
| **URL par défaut** | `http://192.168.1.20:8123/api/services/light/toggle` | Utilisée si le champ URL de l'action est laissé vide. |
| **Header Authorization par défaut** | `Bearer eyJhbGciOi...` | En-tête `Authorization` envoyé automatiquement (token Home Assistant, API Key…). |

### Exemples pratiques

#### Home Assistant (allumer/éteindre une lumière)
1. Dans Home Assistant, cliquez sur votre **Profil** (en bas à gauche) → onglet **Sécurité** → **Jetons d'accès longue durée** → **Créer un jeton**.
2. Dans les paramètres **`⚙`** du plugin Webhook, renseignez :
   - **Header Authorization** : `Bearer VOTRE_JETON_HOME_ASSISTANT`
3. Créez une action **Envoyer Webhook HTTP** sur un bouton :
   - **Méthode** : `POST`
   - **URL** : `http://<IP_HOME_ASSISTANT>:8123/api/services/light/toggle`
   - **Corps JSON** : `{"entity_id": "light.bureau"}`

#### Déclencher un scénario n8n / Make / IFTTT
- **Méthode** : `POST`
- **URL** : l'URL de votre trigger Webhook (ex. `https://mon-n8n.local/webhook/stream-start`)
- **Corps JSON** : `{"event": "stream_started"}`

### Widget LCD
- **Statut Webhook (`1×1`)** : affiche le dernier code retour HTTP (`200 OK`, `204`, erreur…) et la latence en millisecondes.
