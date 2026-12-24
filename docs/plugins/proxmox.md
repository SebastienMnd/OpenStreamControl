# Configuration du plugin Proxmox VE

Le plugin **Proxmox VE** (`com.osc.proxmox`) supervise vos nœuds et VM/LXC en temps réel sur l'écran LCD et permet de piloter leur alimentation (`Start`, `Shutdown`, `Reboot`, `Stop`).
Il gère nativement les **certificats HTTPS auto-signés** de Proxmox VE (aucune manipulation de certificat requise).

---

## 1. Créer un API Token dans Proxmox VE

1. Connectez-vous à l'interface web de votre serveur Proxmox (`https://<IP_PROXMOX>:8006`).
2. Dans l'arborescence de gauche, cliquez sur **Datacenter → Permissions → API Tokens**.
3. Cliquez sur **Add** :
   - **User** : choisissez votre utilisateur (ex. `root@pam` ou un utilisateur dédié `osc@pve`).
   - **Token ID** : donnez un nom court (ex. `openstream`).
   - **Privilege Separation** :
     - **Décoché** *(plus simple)* : le token hérite directement des droits de l'utilisateur sélectionné.
     - **Coché** *(plus sécurisé)* : pensez à ajouter les permissions suivantes sur `/` dans *Datacenter → Permissions → Add → API Token Permission* :
       - `Sys.Audit` *(CPU/RAM du nœud)*
       - `VM.Audit` *(état des VM/LXC)*
       - `VM.PowerMgmt` *(Start / Shutdown / Reboot / Stop)*
4. Cliquez sur **Add** et **copiez immédiatement le Secret** (il ne sera plus jamais affiché).

---

## 2. Configurer le plugin dans OpenStreamControl

1. Cliquez sur **`⚙`** à droite de la catégorie **Proxmox VE**.
2. Renseignez les 3 champs :

| Paramètre | Exemple | Notes |
| --- | --- | --- |
| **URL Proxmox** | `https://192.168.1.10:8006` | Sans `/` final. Le port par défaut est `8006`. |
| **API Token** | `PVEAPIToken=root@pam!openstream=xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx` | Respectez exactement le format `PVEAPIToken=<user>!<tokenId>=<secret>`. |
| **Nœud par défaut** | `pve` | Nom exact du nœud affiché dans l'interface Proxmox. |

3. Cliquez sur **Enregistrer**.

---

## 3. Actions et Widgets disponibles

- **Action — Contrôle VM / LXC** (`guest_power`) : sélectionnez le type (`qemu` ou `lxc`), le **VMID** (ex. `100`) et l'action (`start`, `shutdown`, `reboot`, `stop`).
- **Widget (`2×1`) — Nœud Proxmox (CPU / RAM)** (`node_status`) : affiche la charge CPU et mémoire du nœud en direct.
- **Widget (`1×1`) — État VM / LXC** (`guest_status`) : affiche `ON` / `OFF` et le CPU d'une VM ou d'un conteneur précis.
