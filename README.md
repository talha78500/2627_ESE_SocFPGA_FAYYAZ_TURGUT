# Projet SoC FPGA – DE10-Nano

**Talha FAYYAZ & Iprahim TURGUT** – ENSEA, 3e année ESE – décembre 2026

Ce dépôt regroupe nos 4 TP de SoC FPGA sur la carte **Terasic DE10-Nano**. La carte contient une puce **Cyclone V SoC**, qui réunit dans un même boîtier :

- un **HPS** (*Hard Processor System*) : 2 cœurs ARM Cortex-A9, sur lesquels tourne Linux ;
- un **FPGA**, dans lequel on peut créer notre propre matériel.

Tout l'intérêt de la carte est de faire **travailler les deux ensemble**. C'est ce qu'on a fait, étape par étape, jusqu'à un jeu vidéo complet.

| TP | Sujet | En une phrase |
|---|---|---|
| TP1 | Mise en place du système | On construit un Linux complet pour la carte, de zéro |
| TP2 | Accès à la LED | On pilote une LED depuis Linux, en programme normal puis dans le noyau |
| TP3 | IP custom | On crée notre propre bloc matériel dans le FPGA, avec son driver Linux et ses interruptions |
| TP4 | Projet jeu vidéo | Casse-briques 2 joueurs sur écran HDMI, piloté par 2 encodeurs rotatifs |

**Convention :** chaque bloc de commandes indique où il s'exécute.
- `[PC]` : le terminal du PC de l'école (Ubuntu, x86).
- `[Carte]` : la DE10-Nano, par minicom ou ssh.

**Organisation du dépôt :**

```
tp2/                    codes du TP2 (LED, modules)
tp3/                    codes du TP3 (IP custom_leds, driver, button_counter)
tp4/
  etape1_encodeurs/     IP encodeur, driver /dev/encoder0-1
  etape2_hdmi/          PLL + sortie HDMI 720p (mire)
  etape3_sprites/       IP sprites, driver /dev/sprites
  etape4_jeu/           IP 64 sprites + jeu (jeu.c)
images/rapport/         captures des TP1 à TP3
images/tp4/             captures du TP4 (avec LEGENDE.txt)
emb/                    gros dossier de travail (toolchain, noyau, U-Boot...), ignoré par git
```

---

## TP1 – Mise en place du système

**Objectif :** au départ, la carte n'a aucun système. On prépare tout sur le PC, puis on le copie sur une carte SD.

Voici la chaîne de démarrage qu'on obtient à la fin :

```
ROM de la carte -> SPL -> U-Boot (+ programmation du FPGA) -> noyau Linux -> Debian -> login
```

### 1.1 Récupérer le bon compilateur
Le PC est en x86 et la carte en ARM. Il faut donc un **compilateur croisé** : il tourne sur le PC mais fabrique du code ARM. Les gros fichiers (toolchain, U-Boot, Linux) étaient déjà sur le PC : on les a copiés dans `emb/`, et on a ajouté `emb/` au `.gitignore` parce qu'il est énorme.

```bash
# [PC]
tar -xvf arm-gnu-toolchain-15.2.rel1-x86_64-arm-none-linux-gnueabihf.tar.xz
export CROSS_COMPILE=$PWD/arm-gnu-toolchain-15.2.rel1-x86_64-arm-none-linux-gnueabihf/bin/arm-none-linux-gnueabihf-
```

- **Q – Que fait `wget` ?** Il télécharge un fichier depuis une URL et l'enregistre dans le dossier courant.
- **Q – Que veulent dire `-xvf` ?**
  - `x` : extraire ;
  - `v` : afficher chaque fichier ;
  - `f` : le nom de l'archive suit.
- **Q – Qu'est-ce que `CROSS_COMPILE` ? Pourquoi un tiret à la fin ?** C'est une variable d'environnement, transmise à `make`. Elle contient le début du nom des outils, et les Makefile ajoutent la fin : `...-gcc`, `...-ld`. Le tiret sert à ça. Il faut la refaire dans chaque nouveau terminal, et on l'a souvent oublié.

### 1.2 U-Boot (le bootloader)
U-Boot est le premier vrai programme lancé sur la carte. Il prépare le matériel, programme le FPGA, puis lance Linux.

**Programmer le FPGA au démarrage.** On a modifié `distro_bootcmd` : si `soc_system.rbf` est présent sur la partition FAT, U-Boot le charge (`fpga load`) avant Linux. On s'en est servi dans tous les TP suivants.

![distro_bootcmd modifié](images/rapport/tp1_01_distro_bootcmd.png)

**L'adresse MAC.**
- **Q – Risques d'une MAC aléatoire ?**
  - Le DHCP donnerait une nouvelle IP à chaque démarrage, et on ne retrouverait plus la carte pour `ssh` ou `scp`.
  - Deux cartes pourraient tirer la même MAC.
  - Le réseau de l'école peut bloquer les MAC inconnues.
- **Q – Générer et placer la MAC :** `make -C tools gen_eth_addr` plantait, alors on a compilé l'outil directement avec `gcc`. La MAC `96:64:56:24:55:9f` est mise dans `socfpga_common.h` (`"ethaddr=..."`).

```bash
# [PC]
make ARCH=arm socfpga_de10_nano_defconfig
make ARCH=arm -j 8
```

- **Q – Que veut dire `-j 8` ?** `make` lance 8 compilations en parallèle, pour utiliser plusieurs cœurs du PC.
- **Q – Qu'est-ce que le SPL ?** Un petit programme lancé par la ROM. Il initialise la mémoire DDR, puis y charge U-Boot, qui est trop gros pour la mémoire interne. Le fichier `u-boot-with-spl.sfp` contient les deux.

> **Problème :** le premier `defconfig` a échoué (`Permission denied`, `Kconfig` introuvable). `git status` montrait des centaines de fichiers supprimés : le dépôt U-Boot était abîmé. On l'a recloné et tout est passé.

### 1.3 Le noyau

```bash
# [PC]
make ARCH=arm socfpga_defconfig
make ARCH=arm menuconfig
make ARCH=arm -j 8
```

On obtient `zImage` (le noyau compressé) et `socfpga_cyclone5_de0_nano_soc.dtb` (le device-tree : la description du matériel pour le noyau).

**Q – Les 3 options changées dans `menuconfig` :**
- **Append version information**, décochée : sinon le hash git s'ajoute au nom de version. Les modules doivent avoir exactement la même version que le noyau pour se charger, donc un nom fixe évite les ennuis.
- **Overlay filesystem** : permet de superposer plusieurs dossiers, une couche en lecture seule et une couche modifiable. C'est ce qu'utilise Docker.
- **configfs** : sert à configurer le noyau depuis l'espace utilisateur, notamment pour charger des morceaux de device-tree pour le matériel du FPGA sans redémarrer.

### 1.4 Debian (le root file system)
Le noyau seul ne suffit pas : il faut aussi tous les programmes (shell, `apt`, `systemd`…).

```bash
# [PC]
sudo debootstrap --arch=armhf --foreign trixie rootfs     # 1re étape
sudo chroot rootfs /bin/bash -i
/debootstrap/debootstrap --second-stage                   # 2e étape, dans le chroot
```

- **Q – Debian ? trixie ?** Debian est une distribution Linux libre et stable. trixie est le nom de Debian 13.
- **Q – `chroot` ?** Il ouvre un shell dans lequel `rootfs` devient la racine `/`. On travaille donc « dans » le système de la carte depuis le PC. Les programmes ARM tournent grâce à l'émulateur `qemu-arm-static`.
- **Q – `debootstrap` ?** Il construit un Debian minimal :
  - 1re étape : il télécharge et décompresse les paquets, car il ne peut pas lancer d'ARM ;
  - 2e étape, dans le chroot avec qemu : il les installe vraiment.
- **Configuration dans le chroot :**
  - hostname `de10-tf` ;
  - mot de passe root ;
  - login sur la liaison série (`serial-getty@ttyS0`) ;
  - DHCP sur `end0` ;
  - ssh avec `PermitRootLogin yes` ;
  - `build-essential`.
- **Q – `fstab` ?** C'est la liste de ce qu'il faut monter au démarrage : la partition 2 de la carte SD (ext4) sur `/`, et `/tmp` en RAM (plus rapide, et ça use moins la carte SD).
- **Q – Une locale ?** Ce sont les réglages régionaux : langue, encodage UTF-8, format des dates et des nombres. On a ajouté `en_US.UTF-8`.

### 1.5 La carte SD
On crée une image de 2 Go et on la découpe avec `fdisk` :

| Partition | Contenu |
|---|---|
| 3 (1 Mo, type a2) | SPL + U-Boot, écrits en brut avec `dd` |
| 1 (FAT32) | `zImage`, `.dtb`, `extlinux.conf`, et plus tard `soc_system.rbf` |
| 2 (ext4) | Debian |

- **Q – Une partition ?** Une zone du disque que le système voit comme un disque à part, avec son propre système de fichiers.
- **Q – Une image ?** Une copie exacte, octet par octet, d'un disque entier dans un seul fichier. On la recopie ensuite sur la vraie carte SD avec `dd`. Il faut faire très attention au nom du disque : `dd` efface sans prévenir.

### 1.6 Test sur la carte

```bash
# [PC]
minicom -D /dev/ttyUSB0      # 115200 bauds
```

On voit défiler le SPL, U-Boot, puis le noyau, jusqu'au login root (Linux 7.0, Debian 13, `de10-tf`).

![Login root](images/rapport/tp1_02_login_root.png)

**Q7 – Connexion internet.** Au début, la carte avait bien notre MAC, mais seulement une adresse `169.254.x.x` : elle se l'attribue toute seule quand aucun DHCP ne répond. Le ping vers le PC marchait, mais pas internet.

![IP en 169.254](images/rapport/tp1_03_ip_169_254.png)

Une fois branchée au réseau de la salle, elle a eu une vraie IP par DHCP, et `ping google.com` a marché :

![Ping google](images/rapport/tp1_04_ping_google.png)

**Q8 – hello, world.** `build-essential` est installé, donc on compile directement sur la carte : `gcc hello.c -o hello && ./hello`.

![hello world](images/rapport/tp1_05_hello_world.png)

---

## TP2 – Accès à la LED

**Objectif :** accéder à du matériel depuis Linux, d'abord en programme normal, puis dans le noyau. On utilise la seule LED reliée directement au processeur ARM, `hps_led0`.

### 2.1 En espace utilisateur

**Par le driver existant.** On écrit `1` puis `0` dans `/sys/class/leds/hps_led0/brightness`, en boucle (`led_write.c`), et la LED clignote.

**Directement dans les registres (`mmap`).**
- **Q1-Q3 – Port et broche :** dans le `.dts`, on trouve `gpios = <&portb 24 0>`. C'est donc le `portb` du contrôleur **GPIO1**, broche **24**.

![Device-tree des LEDs](images/rapport/tp2_01_device_tree_leds.png)

- **Q4 – Inclusion de `socfpga.dtsi` :** par des `#include` en cascade. Le `.dts` de la carte inclut `socfpga_cyclone5.dtsi`, qui inclut `socfpga.dtsi`.
- **Q5 – Adresse :** `gpio@ff709000`. Les deux registres utiles sont `0x00` (données, la valeur de sortie) et `0x04` (direction, 1 = sortie).
- **Q6 – Le code :** on ouvre `/dev/mem` (toute la mémoire physique) et on « mappe » la page du GPIO1 dans notre programme.

```c
volatile uint32_t *gpio = mmap(NULL, 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0xFF709000);
gpio[1] |= 1 << 24;       // broche 24 en sortie
gpio[0] ^= 1 << 24;       // inverse la LED
```

`volatile` oblige le compilateur à vraiment faire chaque accès mémoire, sans l'optimiser.

- **Q7 – Test :** la LED clignote.

![Test led_mmap](images/rapport/tp2_02_test_led_mmap.png)

### 2.2 Modules noyau
Les modules sont compilés sur le PC contre les sources du noyau (`KERNEL_SOURCE = .../linux-socfpga`), puis copiés sur la carte avec `scp`. `insmod hello.ko` et `rmmod hello` affichent bien leurs messages dans `dmesg`.

> **Problème :** il fallait ajouter `-fno-pic` dans le Makefile, et activer `PermitRootLogin yes` pour que `scp` en root fonctionne.

**Accès à la LED depuis un module.**
- **Q1-Q2 :** dans le noyau, on ne peut pas utiliser `mmap`. On utilise `ioremap()`, qui donne une adresse virtuelle du noyau pour l'adresse physique du GPIO, puis `readl`/`writel`.
- **Q3 :** l'include nécessaire est `<linux/io.h>`.
- **Q4 – Test :** on coupe d'abord le clignotement automatique (`echo none > .../trigger`). Ensuite, `insmod` allume la LED et `rmmod` l'éteint.

![Module LED](images/rapport/tp2_03_module_led_on_off.png)

**Ajout d'un timer.**
- **Q1 :** un timer noyau appelle une fonction qui inverse la LED, puis se reprogramme pour la période suivante.
- **Q2 :** dans `exit`, on arrête le timer (`timer_delete_sync`) **avant** `iounmap`. Sinon, le timer se déclencherait alors que le code du module a déjà été retiré, et le noyau planterait.

![led_timer](images/rapport/tp2_04_led_timer.png)

> **Problème :** les fonctions du cours (`init_timer`, `setup_timer`, `del_timer`) n'existent plus dans le noyau 7.0. On a utilisé `timer_setup`, `mod_timer` et `timer_delete_sync`.

**Période réglable par `/proc`.**
- **Q1 :** `proc_create()` crée le fichier `/proc/led_period`, avec nos fonctions `read` et `write`.
- **Q2 :** le nom du fichier est un paramètre du module (`module_param(proc_name, charp, 0444)`).
- **Q3 – `write` :** on copie le texte de l'utilisateur dans le noyau (`copy_from_user`) et on le convertit en nombre (`kstrtol`). On vérifie qu'il est entre 10 ms et 10 s, puis on change la période.
- **Q4 – `read` :** `simple_read_from_buffer` gère la position dans le fichier. Le 2e `read` de `cat` renvoie donc 0, ce qui veut dire « fin de fichier ».
- **Q5 – Test :** `echo 100 > /proc/led_period` fait clignoter vite, `echo 2000` lentement. Avec `insmod led_proc.ko proc_name=ma_led`, le fichier s'appelle `/proc/ma_led`.

![Période via /proc](images/rapport/tp2_05_periode_proc.png)

---

## TP3 – IP custom

**Objectif :** créer notre propre bloc matériel (une « IP ») dans le FPGA, le relier au processeur ARM, le déclarer à Linux, écrire son driver, puis gérer des interruptions venant du FPGA.

### 3.1 Configurer le FPGA
Dans Quartus, on crée le projet `blink` (un chenillard en VHDL) pour le FPGA 5CSEBA6U23I7. Le top module doit avoir le même nom que le projet. Après compilation, on convertit le `.sof` en `.rbf` (*File → Convert Programming Files*) et on le copie sur la partition FAT sous le nom `soc_system.rbf`. U-Boot le charge à chaque démarrage, grâce au TP1.

```bash
# [Carte]
mount /dev/mmcblk0p1 /mnt && cp blink.rbf /mnt/soc_system.rbf && umount /mnt && reboot
```

### 3.2 Communication HPS / FPGA
- **Bridges :** ce sont les bus entre l'ARM et le FPGA. On les active dans le `.dts` de la carte (`status = "okay"`, `bridge-enable = <1>` pour `fpga_bridge0` à `fpga_bridge3`). `cat /sys/class/fpga_bridge/*/state` affiche alors 4 × `enabled`.
- **Q3 – Où sont définis les `fpga_bridgeX` ?** Dans `socfpga.dtsi`, commun à toutes les cartes Cyclone V. Dans notre `.dts`, on ne fait que modifier leurs propriétés avec `&fpga_bridgeX`.
- **GHRD :** c'est le projet de référence de Terasic. On l'utilise comme base, on met ses IP à jour (*IP Upgrade*), puis on supprime son `led_pio` pour mettre notre IP.

### 3.3 L'IP `custom_leds`
C'est un esclave **Avalon-MM** (le bus interne d'Intel) avec un seul registre de 8 bits relié aux LEDs. Dans *Platform Designer*, on la branche sur le **lightweight bridge**, à l'adresse `0x0000`. Comme ce bridge est vu par l'ARM à partir de `0xFF200000`, l'IP est en `0xFF200000`.

- **Q12 – Où LED0 clignote-t-elle ?** Dans le top-level Verilog du GHRD : un compteur sur le 50 MHz du FPGA fait basculer LED[0]. Le HPS n'y est pour rien. Les autres LEDs viennent de notre IP.
- **Test rapide :** `blink_leds.c` mappe `0xFF200000` avec `mmap` et écrit `0xFF`/`0x00`. L'offset vient de `hps_0.h`, généré par `sopc-create-header-files`.

### 3.4 Nouveau device-tree
`sopc2dts` et `hps_0.h` donnent la carte mémoire. On ajoute notre nœud dans le `.dts` **de la carte**, et pas dans `socfpga.dtsi`, qui est partagé par toutes les cartes :

```
custom_leds_0: leds@ff200000 {
    compatible = "nca,custom-leds";
    reg = <0xff200000 0x8>;
};
```

Après `make dtbs`, copie du `.dtb` et reboot, le device `ff200000.leds` apparaît dans `/sys/bus/platform/devices/`.

### 3.5 Le driver
`driver_leds.c` est un **platform driver**. Quand le noyau trouve un nœud `compatible = "nca,custom-leds"`, il appelle notre `probe`. Cette fonction :
1. réserve la mémoire du device ;
2. mappe les registres ;
3. allume les LEDs ;
4. crée `/dev/custom_leds`.

- **Q5-Q6 :** `dmesg` montre `leds_probe`, le device est lié au driver, et `/dev/custom_leds` existe.

![Driver custom_leds](images/rapport/tp3_01_driver_custom_leds.png)

- **Q7 :** `echo 0xAA > /dev/custom_leds` allume une LED sur deux, et `cat` relit la valeur. Le décimal et l'hexadécimal marchent tous les deux.

![echo / cat](images/rapport/tp3_02_echo_cat_custom_leds.png)

### 3.6 Interruptions : `button_counter`
**But :** écrire de zéro un module qui compte les appuis sur KEY0 et KEY1, grâce aux interruptions de l'IP `button_pio`.

```
bouton -> button_pio (edgecapture) -> ligne IRQ 1 de f2h_irq0 -> GIC (SPI 41) -> notre handler
```

- **Q1 – Adresse et IRQ de `button_pio` :** registres à l'offset `0x5000` (16 octets), interruption `<0 41 1>`.
- **Q2 – Où va sa sortie `irq` ?** Sur l'IRQ **1** du bus `f2h_irq0` du HPS, en passant par l'ILC qui ne fait que relayer. Comme `f2h_irq0` commence à la SPI 40, on a 40 + 1 = 41.

![IRQ de button_pio](images/rapport/tp3_03_irq_button_pio.png)

**Le nœud du device-tree :**

```
button_counter: buttons@ff205000 {
    compatible = "nca,button-counter";
    reg = <0xff205000 0x10>;
    interrupts = <0 41 4>;
};
```

- **Q – `reg` :** les registres commencent à `0xff205000` et font `0x10` octets. Ce n'est pas la même adresse que dans `soc_system.dts`, parce que `sopc2dts` donne l'adresse *dans* le bridge (`0x5000`) : `0xff200000 + 0x5000 = 0xff205000`.
- **Q – Les 3 valeurs de `interrupts` :** `0` = interruption de périphérique (SPI), `41` = son numéro, `4` = déclenchement sur niveau haut. On met « niveau » parce que le PIO garde sa sortie à 1 tant qu'on n'a pas acquitté.
- **Q – Pourquoi pas `altr,pio-1.0` ?** Cette chaîne est déjà gérée par le driver GPIO d'Altera, compilé dans le noyau. Il prendrait le matériel à notre place, et notre module ne serait jamais appelé.

**Le module :**
- **`probe`** : il récupère les registres et l'IRQ, met le matériel dans un état propre, enregistre le handler, et active les interruptions **seulement à la fin**.
- **Handler** : il lit `edgecapture` pour savoir quel bouton a été appuyé, l'**acquitte**, puis incrémente le compteur.
- **`remove`** : il coupe les interruptions et affiche le total.

![Test button_counter](images/rapport/tp3_04_test_button_counter.png)

**Questions :**
1. **Le compteur est-il le même que `/proc/interrupts` ?** Oui, 6 et 6. Ils pourraient différer si la ligne d'IRQ était partagée avec un autre périphérique.
2. **Plusieurs interruptions pour un seul appui ?** Un bouton mécanique rebondit. Ici on n'a vu aucun rebond (6 appuis = 6 interruptions), car le GHRD filtre déjà les boutons. Sinon, on pourrait filtrer :
   - côté matériel : un filtre RC, ou un anti-rebond dans le FPGA ;
   - côté logiciel : ignorer les interruptions qui arrivent moins de ~20 ms après la précédente.
3. **Si on n'acquitte pas `edgecapture` ?** La sortie reste à 1. Comme l'IRQ est déclenchée sur niveau, elle se redéclenche en boucle dès la sortie du handler : c'est une « tempête d'interruptions », et la carte se fige.
4. **Pourquoi 41 n'apparaît pas dans le code ?** Le numéro vient du device-tree. Le noyau le traduit en numéro Linux (ici 49), et le driver le récupère avec `platform_get_irq`. Si on change le câblage, seul le `.dts` change.
5. **Pourquoi afficher le compteur dans `remove` et pas dans `exit` ?** Le compteur est rangé dans la structure du device, créée dans `probe`. Seule `remove` y a accès. `exit` ne connaît aucun device, et la mémoire est libérée juste après `remove`.

---

## TP4 – Projet jeu vidéo : casse-briques 2 joueurs

**Objectif :** faire un vrai jeu sur un écran HDMI, avec deux joueurs qui contrôlent chacun une raquette avec un **encodeur rotatif** de la carte d'extension **TELECRAN**.

On a découpé le travail en 4 étapes. Chacune a été testée avant de passer à la suivante :

| Étape | Ce qu'on ajoute | Test |
|---|---|---|
| 1 | IP encodeur ×2 + driver | on tourne les encodeurs et on lit le nombre de crans |
| 2 | PLL + sortie HDMI 720p | une mire de couleurs à l'écran |
| 3 | IP sprites + driver avec interruption de frame | des rectangles qui bougent |
| 4 | 64 sprites + le jeu en C | on joue |

Vue d'ensemble de ce qu'on a construit :

```
 Encodeur G ──> IP encodeur 0 ─┐                                    ┌─> /dev/encoder0 ─┐
 Encodeur D ──> IP encodeur 1 ─┼─ lightweight bridge ─ ARM (Linux) ─┼─> /dev/encoder1 ─┼─> jeu.c
                IP sprites   <─┘     (0xFF200000)         ▲          └─> /dev/sprites  ─┘
                   │   └──── interruption à chaque image ──┘
                   ▼
          générateur HDMI 1280x720 @ 60 Hz (horloge pixel 74,25 MHz) ──> écran
```

Pour voir l'image sur le PC, on a utilisé un **boîtier de capture HDMI** ouvert dans VLC.

### Étape 1 – Les encodeurs

**L'IP.** On a réutilisé le VHDL d'encodeur fourni par le prof. Il filtre les rebonds (`DEBOUNCE_CYCLES = 50000`, soit 1 ms à 50 MHz), décode les signaux A/B du codeur et compte les crans. Le processeur lit un compteur signé : le **déplacement depuis la dernière lecture**. La lecture remet ce compteur à zéro.

> **Problème :** Platform Designer n'arrivait pas à analyser le fichier (« *does not contain any signals* »). Le VHDL faisait un `case` directement sur une concaténation (`prev_ab & cur_ab`), ce que le mode VHDL-93 de l'outil refuse. On l'a corrigé en passant par une variable intermédiaire :
> ```vhdl
> tr := prev_ab & cur_ab;
> case tr is ...
> ```

![Composant encoder](images/tp4/tp4_e1_06_composant_encoder_ok.png)

**Dans Platform Designer**, on a créé deux instances, une par joueur, sur le lightweight bridge :

| IP | Adresse dans le bridge | Adresse vue par l'ARM |
|---|---|---|
| `avalon_encoder_0` | `0x6000` | `0xFF206000` |
| `avalon_encoder_1` | `0x7000` | `0xFF207000` |

![Address map](images/tp4/tp4_e1_09_address_map_encodeurs.png)

**Dans le top-level** (`DE10_NANO_SoC_GHRD.v`), on a ajouté les 4 broches `ENC_LEFT_A/B` et `ENC_RIGHT_A/B` (AF27, AF28, AA26, AA13, en 3.3-V LVTTL).

> **Problèmes :** les ports étaient d'abord déclarés en double dans le top-level. Ensuite, les affectations de broches écrites à la main dans le `.qsf` n'étaient pas prises en compte : le fitter avait placé les broches au hasard. On les a donc fixées dans le **Pin Planner**, et là ça a marché.

![Pin planner OK](images/tp4/tp4_e1_14_pin_planner_encodeurs_ok.png)

**Test, puis driver.** On a d'abord fait un test avec `mmap` (`enc_test.c`) : les deux encodeurs répondent indépendamment, et le signe dépend du sens de rotation. On a ensuite ajouté deux nœuds `compatible = "nca,encoder"` au device-tree et écrit **un seul driver** qui gère les deux encodeurs. À chaque `probe`, il crée `/dev/encoder0` puis `/dev/encoder1`. Un `read` de 4 octets renvoie le déplacement en `int32`.

```bash
# [Carte]
insmod encoder.ko
od -A n -t d4 -N 4 /dev/encoder0      # 0 au repos, -34 après quelques crans
```

![Driver encodeur](images/tp4/tp4_e1_17_driver_encoder_ok.png)

> **Problème :** à la compilation du driver, `make` utilisait des options x86. On avait oublié `export ARCH=arm` dans le nouveau terminal.

### Étape 2 – La sortie HDMI

Pour du **720p à 60 images/s**, il faut une horloge pixel de **74,25 MHz**, alors que la carte n'a que du 50 MHz. On a donc ajouté une **PLL** (IP Intel) qui fabrique cette horloge. Elle donne en réalité 74,2424 MHz, ce qui suffit largement pour l'écran.

On a ensuite écrit un petit bloc `hdmi_top.vhd` qui assemble trois choses :
- la PLL ;
- `adv7513_config`, fourni par le prof : il configure par I²C la puce HDMI ADV7513 de la carte ;
- `hdmi_generator`, fourni par le prof : il produit les signaux de synchronisation, les coordonnées `x, y` du pixel courant, et un signal « zone visible ».

Pour tester, on a affiché une mire : rouge = x mod 256, vert = y mod 256, bleu fixe.

![Mire HDMI](images/tp4/tp4_e2_05_mire_hdmi_720p.png)

On voit 5 tuiles en largeur (1280 = 5 × 256) et une 3e rangée coupée (720 = 2 × 256 + 208). La résolution est donc la bonne.

### Étape 3 – L'IP sprites

**L'idée.** Le FPGA n'a pas assez de mémoire pour stocker une image complète. On ne dessine donc pas pixel par pixel : on décrit des **sprites**, des rectangles de couleur avec une position et une taille. Pour chaque pixel, l'IP regarde quels rectangles le couvrent et prend la couleur du **sprite de plus grand numéro** (il passe devant les autres). Si aucun sprite ne couvre le pixel, elle affiche la couleur de fond.

**Les registres** (2 Ko, base `0xFF208000`) :

| Adresse | Registre | Contenu |
|---|---|---|
| `16k + 0` | POS du sprite k | x (bits 15-0), y (bits 31-16) |
| `16k + 4` | SIZE | largeur, hauteur |
| `16k + 8` | COLOR | RGB 24 bits, bit 31 = visible |
| `0x400` | CTRL | écrire 1 = COMMIT |
| `0x404` | IRQ | bit 0 = interruption en attente (écrire 1 pour acquitter), bit 1 = activée |
| `0x408` | FRAME | compteur d'images |
| `0x40C` | BG | couleur du fond |

**Pas d'image à moitié dessinée.** Le processeur écrit dans des registres « brouillon ». Quand il a fini, il écrit **COMMIT**. Le FPGA attend alors la fin de l'image en cours (le *blanking*) pour recopier le brouillon dans les registres affichés. On ne voit donc jamais un mélange de deux états du jeu.

**Une interruption par image.** À chaque début d'image, l'IP lève une interruption. Le jeu n'a pas besoin d'attendre « au hasard » : il est réveillé exactement 60 fois par seconde.

**Deux horloges.** Le bus Avalon tourne à 50 MHz et l'affichage à 74,25 MHz. Les signaux qui passent d'un monde à l'autre (COMMIT, début d'image) sont transférés proprement par des **synchroniseurs** (une bascule qui change d'état, suivie de 2 registres).

**Dans Platform Designer :** `sprites_0` est en `0x8000`, son interruption est sur l'**IRQ 3** de `f2h_irq0`, ce qui donne la SPI 43 dans le device-tree (40 + 3). Le conduit vidéo est exporté vers le top-level.

> **Problèmes :**
> - L'IP était d'abord placée en `0x0000`, en conflit avec `custom_leds`. On l'a déplacée en `0x8000`.
> - On avait aussi relié l'IRQ à l'ILC, ce qui donnait une erreur, car l'ILC n'accepte que les IRQ 0 à 2. On a gardé uniquement le lien vers le HPS.
> - Dans le Component Editor, plusieurs signaux étaient mal rangés : `irq` dans l'esclave Avalon, des types de conduit faux. Le temps de lecture devait aussi être réglé à 1 cycle.

![Système final](images/tp4/tp4_e3_05_sprites_systeme_final.png)

**Test avec `mmap`, puis driver.** Un premier programme écrivait directement dans les registres. On a obtenu un fond, des raquettes, des briques et une balle qui rebondit.

![Test sprites](images/tp4/tp4_e3_09_test_sprites_mmap.png)

On a ensuite écrit le driver `/dev/sprites`, qui suit le modèle de l'annexe du sujet :
- **`read`** : il **bloque jusqu'à la prochaine image** (il est réveillé par l'interruption), puis renvoie le numéro d'image ;
- **`pwrite`** : il écrit dans les registres à l'offset demandé. On peut tout écrire d'un coup (64 sprites × 16 octets), puis faire un COMMIT.

```
sprites@ff208000 {
    compatible = "nca,sprites";
    reg = <0xff208000 0x800>;
    interrupts = <0 43 4>;
};
```

![Driver sprites](images/tp4/tp4_e3_10_driver_sprites_ok.png)

`/proc/interrupts` montre bien la ligne `GIC-0 75 Level ff208000.sprites` (75 = 43 + 32), et le compteur augmente de 60 par seconde.

### Étape 4 – Le jeu

**Passer à 64 sprites.** Les 16 sprites du début ne suffisaient pas pour 50 briques, 2 raquettes, une balle et les scores. On a donc mis `N_SPRITES = 64`. La compilation est passée (31 % du FPGA), **mais pas le timing** :

![Timing échoué](images/tp4/tp4_e4_02_timing_64_sprites_echec.png)

> **Problème :** il manquait −5,6 ns sur l'horloge pixel. À 74,25 MHz, on n'a que 13,5 ns par pixel, et comparer 64 rectangles puis choisir le plus prioritaire en un seul coup prenait trop de temps. Deux corrections :
> 1. **Découper le travail en 3 étapes** (pipeline) :
>    - les bornes de chaque sprite (x début et fin, y début et fin) sont calculées une seule fois au COMMIT, et plus à chaque pixel ;
>    - étape 1 : chaque sprite regarde s'il touche le pixel ;
>    - étape 2 : on choisit le gagnant dans des groupes de 16 ;
>    - étape 3 : on choisit entre les 4 gagnants (ou le fond).
>
>    L'image est simplement décalée d'un pixel de plus, ce qu'on compense dans `hdmi_top` (`PIXEL_LATENCY => 3`).
> 2. **Dire à Quartus que les deux horloges sont indépendantes** (`set_clock_groups -asynchronous` dans le `.sdc`). Sans ça, il essayait de chronométrer des chemins qui passent déjà par nos synchroniseurs.
>
> Avant de recompiler, on a vérifié le nouveau VHDL avec **GHDL** et un testbench (3 images, 0 erreur). C'est là qu'on a vu que `GROUP` est un mot réservé du VHDL : on a renommé la constante en `GRP_SIZE`.

![Timing OK](images/tp4/tp4_e4_03_timing_64_sprites_ok.png)

Après ces corrections, toutes les marges sont positives (+3,2 ns sur l'horloge pixel).

> **Problème bête mais long à trouver :** sur la carte, les briques et la balle n'apparaissaient pas. On voyait seulement les sprites de numéro inférieur à 13, comme avec l'ancienne IP à 16 sprites. On a comparé les `md5sum` du `.rbf` sur le PC, sur la carte et sur la carte SD : ils étaient identiques. Avec `ls -l`, on a vu que le `.rbf` (17:13) était **plus vieux que le `.sof`** (18:13) : on avait recompilé, mais oublié de régénérer le `.rbf`. On l'a régénéré en ligne de commande :
> ```bash
> # [PC]
> quartus_cpf -c DE10_NANO_SoC_GHRD.sof soc_system.rbf
> ```

**La boucle du jeu** (`jeu.c`) suit exactement l'annexe du sujet. À chaque image :

```c
read(fs, &frame, 4);               // attend l'image suivante (interruption)
d1 = read_encoder(e0);             // crans tournés depuis la dernière image
d2 = read_encoder(e1);
update(d1, d2);                    // raquettes, balle, briques, tirs, vies
draw();                            // remplit la copie locale des 64 sprites
pwrite(fs, regs, 1024, 0);         // envoie les 64 sprites d'un coup
write_reg(fs, 0x400, 1);           // COMMIT : affiché à la prochaine image
```

Le jeu compte les images manquées, et on en a toujours eu **0** : tout le calcul tient largement dans les 16 ms d'une image.

![Jeu](images/tp4/tp4_e4_04_jeu_64_sprites.png)

**Les règles du jeu final :**
- les deux raquettes sont verticales, à gauche (joueur 1, verte) et à droite (joueur 2, rouge) ;
- au centre, un mur de **50 briques** (5 × 10) que la balle casse ;
- l'angle du rebond dépend de l'endroit où la balle touche la raquette ;
- chaque joueur a **5 vies**, affichées par une barre en haut de l'écran. On perd une vie si la balle passe derrière sa raquette ;
- au début, la balle est **collée à la raquette du joueur 1** pendant 2 s : il peut viser. Ensuite, c'est celui qui a perdu la balle qui sert ;
- quand toutes les briques sont cassées, le mur revient.

**Le menu à l'écran.** On ne voulait pas choisir le mode dans le terminal. Le menu est donc dessiné **avec les sprites eux-mêmes** : 3 cases avec un grand chiffre en « 7 segments » et une petite icône. On tourne un encodeur pour déplacer le cadre blanc. Si on ne touche plus à rien, une barre se remplit, et la partie démarre au bout de 2,5 s.

| Mode | Ce qui se passe |
|---|---|
| 1 Normal | le casse-briques classique |
| 2 Tirs | des briques tirent des traits jaunes vers les raquettes ; être touché fait perdre 1 vie |
| 3 Bombes (le plus dur) | les tirs, plus des bombes clignotantes qui **suivent la raquette** et **explosent au contact** (grand flash orange, −2 vies) |

Après un coup, la raquette clignote en blanc pendant 1 s, pendant laquelle elle est invincible. À la fin de la partie, un grand rectangle de la couleur du gagnant clignote, puis on revient au menu.

**Répartition des 64 sprites pendant une partie :**

| Sprites | Rôle |
|---|---|
| 0 | barre du mode (en haut au centre) |
| 1-2 | raquettes |
| 3-4 | barres de vies |
| 5-10 | tirs et bombes |
| 11-12 | explosions |
| 13-62 | 50 briques |
| 63 | balle (numéro le plus grand, donc toujours devant) |

Pendant le menu, les mêmes sprites sont réutilisés pour dessiner les cases, les chiffres et les icônes (environ 25 sprites).

**Réglages après les premiers essais :**
- les raquettes étaient trop lentes. On est passé à 8 pixels par cran, avec une **accélération** : plus on tourne vite, plus la raquette va loin ;
- l'image avait du retard et saccadait dans VLC. Ce n'était pas la carte (0 image manquée) mais la capture : le tampon de VLC et le format vidéo. Avec ces options, le jeu devient fluide :
  ```bash
  # [PC]
  vlc v4l2:///dev/video1 --live-caching=0 --v4l2-chroma=MJPG --v4l2-width=1280 --v4l2-height=720 --v4l2-fps=60
  ```
  Sur un vrai écran HDMI branché directement, il n'y a pas ce retard.

### Lancer le jeu

```bash
# [PC] après la compilation Quartus
quartus_cpf -c DE10_NANO_SoC_GHRD.sof soc_system.rbf
scp soc_system.rbf root@<ip>:~
cd jeu && make -B && scp jeu root@<ip>:~

# [Carte]
mount /dev/mmcblk0p1 /mnt && cp soc_system.rbf /mnt/ && umount /mnt && reboot
insmod encoder.ko
insmod sprites.ko
./jeu                     # Ctrl+C pour quitter (l'écran est effacé)
```

Le device-tree de la carte doit contenir les nœuds `encoder@ff206000`, `encoder@ff207000` et `sprites@ff208000`.

---

## Conclusion

On a commencé par construire Linux pour la carte (TP1), puis on a appris à piloter une LED depuis Linux et depuis le noyau (TP2). On a ensuite créé notre propre IP dans le FPGA, avec son device-tree, son driver et ses interruptions (TP3). Pour le projet (TP4), on a refait la même méthode pour chaque bloc : les encodeurs, la sortie HDMI, puis l'IP sprites, qu'on a passée à 64 sprites. Pour finir, on a écrit le jeu vidéo : un casse-briques à deux joueurs, avec un menu à l'écran, 3 modes, des tirs, des bombes et des vies. Voilà, c'est fait.

Projet réalisé par **Talha FAYYAZ** et **Iprahim TURGUT** – ENSEA, 3e année ESE, 2026-2027.

## Références
- Énoncés des TP SoC FPGA – ENSEA, et dépôt du prof : <https://github.com/lfiack/ENSEA_3ESE_socfpga_public>
- Tutoriel DE10-Nano de zangman : <https://github.com/zangman/de10-nano>
- Terasic DE10-Nano (CD-ROM, GHRD) : <https://www.terasic.com.tw>
