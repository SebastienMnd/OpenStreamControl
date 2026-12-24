# Configuration du plugin Uptime Kuma

Le plugin **Uptime Kuma** (`com.osc.uptimekuma`) interroge l'API publique d'une **Status Page** Uptime Kuma pour afficher le nombre de services **UP / Total** et la latence sur l'écran LCD du Stream 200 XLR. **Aucune clé API n'est nécessaire.**

---

## 1. Créer ou retrouver une Status Page dans Uptime Kuma

1. Ouvrez votre interface **Uptime Kuma** (ex. `http://192.168.1.10:3001`).
2. Dans le menu en haut, cliquez sur **Status Pages** (*Pages de statut*).
3. Ouvrez une page existante ou cliquez sur **+ New Status Page** :
   - Choisissez un **Slug** (ex. `default` ou `homelab`) — l'URL publique de la page sera `http://192.168.1.10:3001/status/<slug>`.
   - Ajoutez les moniteurs que vous souhaitez surveiller sur cette page, puis cliquez sur **Save**.

---

## 2. Configurer le plugin dans OpenStreamControl

1. Cliquez sur **`⚙`** à droite de la catégorie **Uptime Kuma**.
2. Renseignez les 2 champs :

| Paramètre | Exemple | Description |
| --- | --- | --- |
| **URL Uptime Kuma** | `http://192.168.1.10:3001` | URL racine de votre instance (HTTP ou HTTPS), sans `/status/...` ni `/` final. |
| **Slug Status Page** | `default` | Identifiant de la page de statut (la partie après `/status/`). |

3. Cliquez sur **Enregistrer**.

---

## 3. Actions et Widgets disponibles

- **Widget (`1×1`) — Statut Services** (`status_summary`) : affiche le titre personnalisé, le ratio `UP / Total` (vert si 100 % UP, rouge si un service est tombé) et le délai de rafraîchissement configurable.
- **Action — Actualiser Uptime Kuma** (`refresh`) : force une vérification immédiate depuis un bouton.
