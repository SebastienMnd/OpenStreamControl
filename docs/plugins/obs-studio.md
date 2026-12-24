# Configuration du plugin OBS Studio

Le plugin **OBS Studio** (`com.osc.obs`) communique directement avec le serveur **OBS WebSocket v5** (intégré nativement depuis OBS Studio 28+), sans aucun plugin tiers à installer dans OBS.

---

## 1. Activer le serveur WebSocket dans OBS Studio

1. Ouvrez **OBS Studio** (version 28 ou supérieure).
2. Dans la barre de menu en haut, cliquez sur **Outils → Paramètres du serveur WebSocket** (*Tools → WebSocket Server Settings*).
3. Cochez **Activer le serveur WebSocket** (*Enable WebSocket server*).
4. Dans la section **Paramètres du serveur** :
   - **Port du serveur** : laissez **`4455`** (valeur par défaut).
   - **Activer l'authentification** : cochez cette case (recommandé).
   - **Mot de passe du serveur** : cliquez sur **Générer un mot de passe** ou saisissez le vôtre, puis cliquez sur **Afficher les informations de connexion** pour le copier.
5. Cliquez sur **Appliquer** puis **OK**.

---

## 2. Configurer le plugin dans OpenStreamControl

1. Cliquez sur l'icône **`⚙`** à droite de la catégorie **OBS Studio** dans le panneau de gauche.
2. Renseignez les 3 champs :

| Paramètre | Valeur recommandée | Description |
| --- | --- | --- |
| **Hôte OBS WebSocket** | `127.0.0.1` | `127.0.0.1` si OBS tourne sur le même PC, ou l'IP locale du PC de stream (ex. `192.168.1.50`) en setup double PC. |
| **Port WebSocket** | `4455` | Doit correspondre au port configuré dans OBS Studio. |
| **Mot de passe OBS** | *(votre mot de passe)* | Laissez vide uniquement si l'authentification est désactivée dans OBS. |

3. Cliquez sur **Enregistrer**.

> **Setup Double PC :** Si OBS tourne sur un second PC, autorisez le port **TCP 4455** dans le pare-feu Windows du PC de stream.

---

## 3. Actions et Widgets disponibles

### Actions (Boutons)
- **Changer de scène OBS** (`set_scene`) : saisissez le **nom exact** de la scène telle qu'elle apparaît dans OBS (sensible à la casse, ex. `Jeu`, `Just Chatting`, `Pause`).
- **Démarrer / Arrêter Stream** (`toggle_stream`) : lance ou coupe le direct.
- **Démarrer / Arrêter Enregistrement** (`toggle_record`) : lance ou arrête l'enregistrement local.
- **Mute / Unmute source OBS** (`toggle_mute`) : saisissez le **nom exact** de la source audio dans OBS (ex. `Mic/Aux`, `Audio du Bureau`).

### Widget (Écran LCD)
- **Statut OBS (LIVE / Scène)** (`obs_status`, taille `2×1`) : affiche en direct le nom de la scène active ainsi que l'état **LIVE** et **REC**.

---

## Dépannage rapide
- **Le statut reste sur `OFFLINE`** : vérifiez qu'OBS Studio est bien lancé, que le serveur WebSocket est activé sur le port `4455`, et que le mot de passe ne contient pas d'espace avant/après.
- **La scène ne change pas** : vérifiez l'orthographe exacte (majuscules/accents) du nom de scène dans OBS.
