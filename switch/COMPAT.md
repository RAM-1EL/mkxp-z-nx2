# mkxp-z NX2 : compatibilité et bugs

Suivi de la campagne de tests sur console. Une ligne par jeu, un identifiant par bug.

## Outils

- **Avant le test :** `ruby switch/tools/nx2-gameinfo.rb <dossier | jeu.mkxpz>`.
  - Donne RGSS, version d'Essentials, Ruby attendu.
  - Liste les risques : Win32API, souris, vidéos, MIDI, threads, réseau, polices.
- **Pendant le test :** `trace = on` dans `sdmc:/mkxp/config.ini`, pour la première session d'un jeu.
  - La trace ajoute toutes les 10 s une ligne `perf` (FPS par rapport à la cible du jeu, pire image, GC, mémoire).
  - Elle note aussi les lectures lentes : `File.open` à partir de 50 ms, `load_data`, `Marshal.load` et `Audio` à partir de 20 ms.
- **Après le test :** copier `sdmc:/mkxp/logs/mkxp.log` et `mkxp-err.log` sur le Bureau, puis lancer
  `python3 switch/tools/nx2-logscan.py`.
  - `--prev` lit la session d'avant, `--all` montre tout.
  - Le rapport donne : fin de session (crash ou non), boîtes de message, exceptions Ruby, Win32API, fichiers
    introuvables, polices manquantes, pauses de 200 ms ou plus, lectures lentes, FPS, mémoire, messages du moteur.

## Classement

- **Catégorie :**
  - port : bug de notre code ;
  - upstream : bug de mkxp-z ;
  - jeu : bug ou choix du jeu, aussi présent sur PC ;
  - Windows : fonction Windows impossible sur Switch.
- **Priorité :**
  - P1 : crash ou blocage ;
  - P2 : sauvegarde ;
  - P3 : graphismes ou son ;
  - P4 : confort.

## Jeux

| Jeu | Version | Essentials | RGSS | Statut | Testé (build) | Notes |
|---|---|---|---|---|---|---|
| Xenoverse | (copie de l'utilisateur) | ancien, structure ≤ v18 (commentaires : v13, v16.2) | 1 (XP) | **Jouable** : partie complète, endgame, combats, neige ; 40 fps (60 en combat et dans les menus, voulu par le jeu) | c876000 | B1 corrigé. Intro .avi sautée par le jeu lui-même sous mkxp-z (B5). |
| Infinite Fusion | (copie de l'utilisateur, zip 6 Go) | v19.1 (Ruby 3, livré avec mkxp-z sur PC) | 1 (XP, RGSS104E) | **Jouable** : démarrage 3 s, menus fluides, son propre (B21), avance rapide ×4 pleine vitesse (le jeu tourne à 40 fps) ; reste un gel de ~4 s + 2 s à l'écran titre (chargement des données, accepté) | a6ec345 | 2,2 Go de jeu ; le zip d'origine contient en plus .git et un updater, retirés dans Z:\InfiniteFusion.mkxpz (non compressé, 2,4 Go). HTTPLite (sprites, Secret Bases, Mystery Gift) : NX2 n'a pas de HTTP, mais chaque appel du jeu a un `rescue`, donc jeu hors ligne attendu, souris (éditeurs de debug seulement), 29 000 fichiers. |
| Pokémon Uranium | 1.4.1 (copie de l'utilisateur, Z:\Uranium.mkxpz non compressé, 508 Mo, sans .exe/.dll) | v16/v17 (Elite Battle, scripts Klein, FmodEx) | 1 (XP, RGSS102E) | **Jouable** : écran titre, touches (manette simulée en XInput), musique (FmodEx simulé), sauvegarde, combats ; Moki Town à 60 fps ; reste un petit ralentissement à l'entrée de Moki Town (chargement des images, accepté) | ff159c4 | `Uranium.ini` et `Uranium.rgssad` au lieu de Game.* : reconnus (INI avec section [Game]). `RGSS Linker.dll` (LoadError sinon) et `RGSS FmodEx.dll` (musique) simulés dans nx_compat.rb, la musique passe par l'audio de mkxp-z. Sans effet sur Switch : KleinBitmap.dll (effet de stats en combat), rubyscreen.dll (captures), gif.dll (3 GIF dans les cartes 101 et 121 : image vide attendue), en ligne (sockets), vérification de version (menu, réseau absent). 6 MIDI : muets sans soundfont. Le jeu a un « Joiplay Fix » : déjà prévu pour mkxp. |
| Pokémon Insurgence | 2.0.3, portage mkxp-z officiel (copie de l'utilisateur, Z:\Insurgence.mkxpz non compressé, 792 Mo, sans .exe/.dll) | Essentials v16/v17 réécrit pour Ruby 3 (pas d'Essentials::VERSION) | 1 (XP, RGSS102E) | **Jouable** : nouvelle partie, sauvegarde, musique, combats, expérience, avance rapide (~150 images/s) ; logique 7-9 ms par image à 40 fps ; les cartes H-Mode7 s'affichent à plat (B33) | c92e328 | Livré avec un mkxp.json et sa propre couche Platform (002_Platform.rb) : Win32API remplacé par des stubs, StringInput#getc/getbyte déjà corrigés, sockets en TCPSocket Ruby. Les corrections Ruby 1.8 de nx_compat ne changent rien à ses scripts (vérifié sur les 218). Risque : 7 cartes H-Mode7 (vues de vol au-dessus de Torren et Holon, Trône de l'Hégémon) appellent la vraie bibliothèque native hmode7 (dll/so/dylib), absente sur Switch. Fonctions en ligne (combats, échanges) à faire échouer proprement hors ligne. |

Statuts possibles : Jouable, Jouable avec défauts, Bloquant, Ne démarre pas.

## Bugs

| ID | Jeu | Symptôme | Cause | Catégorie | Priorité | Statut |
|---|---|---|---|---|---|---|
| B1 | Xenoverse | Freeze de 3,5 s entre l'écran titre et le menu Continuer | `readItemList` revient en arrière dans `items.dat`, compressé dans l'archive : PhysFS décompresse de nouveau depuis le début | port | P4 | Corrigé c876000 (validé console) |
| B2 | Xenoverse | `RuntimeError: Type 0 not supported` (043_SpriteWindow.rb:369), invisible pour le joueur | Lecture de la langue dans le registre Windows ; le stub Win32API répond 0, le jeu rattrape l'erreur | Windows | — | Sans effet |
| B3 | Xenoverse | `Primary font not found: Roboto Mono Regular`, `Fallback font not found: Lucida Console` | Police de la console de debug du moteur, absente | upstream | P4 | À vérifier : visible quelque part ? |
| B4 | Xenoverse | `Invalid variable in configuration: smoothScaling` | Le mkxp.json du jeu (pour un ancien mkxp-z) utilise une option renommée depuis | jeu | — | Sans effet (NX2 a sa propre option `scaling`) |
| B5 | Xenoverse | Cinématique d'intro absente | `pbCallTitle` saute la vidéo quand `$MKXP` est défini ; de toute façon .avi, alors que mkxp-z ne lit que .ogv | jeu | P4 | Reporté (demanderait une conversion et un mod par jeu) |
| B6 | Infinite Fusion | Crash juste après l'écran titre (`NoMethodError: undefined method 'get' for module HTTPLite`, HttpCalls.rb:38) | Le build NX2 n'a pas de HTTP : `HTTPLite.get` n'existait pas, alors que mkxp-z sur PC hors ligne lève `MKXPError`, que le jeu rattrape | port | P1 | Corrigé 232fc44, validé console (le jeu continue hors ligne) |
| B7 | Infinite Fusion | Texte coupé à mi-hauteur (menu de langue, etc.) | Polices Power Green / Fusion Poke Pixel avec descender `hhea` positif : FreeType garde le signe, `TTF_FontHeight` vaut la moitié de la hauteur réelle | port (polices du jeu malformées) | P3 | Corrigé 232fc44, validé console |
| B8 | Infinite Fusion | Écrans de chargement longs : 6,4 s au démarrage, 5,5 s avant le titre | Marshal.load de gros fichiers (messages.dat 6,8 Mo, PkmnAnimations 12,8 Mo) et surtout 42 GC en 10 s avec 1,4 million d'objets vivants | port (réglage) | P4 | GC réglé dans 232fc44 : 8 GC au lieu de 42, mais temps inchangés (≈5,5 s) ; la vraie cause du freeze du titre est B12. Reste ≈2 s de Marshal.load au démarrage |
| B9 | tous | Ligne `perf` : mémoire 9116/9120 Mo dès le début | Le système compte tout le tas réservé par newlib au démarrage | port (outil) | — | mallinfo lisait 0 (libounce utilise mimalloc) : heap.h de libounce, à valider |
| B10 | Infinite Fusion | `TypeError: incompatible marshal file format` au démarrage | Le jeu essaie Marshal.load sur des données zlib, puis rattrape l'erreur | jeu | — | Sans effet |
| B11 | Infinite Fusion | Crash à l'écran de chargement (`Errno::EINVAL ... game:/game:keybindings.mkxp1`) | `System.data_directory` valait `game:/game:` : std::filesystem croit `game:/` relatif et colle le dossier courant devant. Essentials v19+ y met aussi ses sauvegardes | port | P1 | Corrigé et validé (le jeu passe l'écran de chargement) |
| B12 | Infinite Fusion | Freeze ≈4,5 s en appuyant sur A pendant l'intro (Ectoplasma) | Le titre retourne ses sprites pixel par pixel (`mirror_horizontally` : ≈80 000 `set_pixel`) ; chaque `set_pixel` = un envoi 1×1 au GPU, très lent via zink/Vulkan | port | P3 | `set_pixel` groupés : pas suffisant, gel toujours là (≈5 s) ; cause à mesurer avec les horodatages de la trace |
| B13 | tous | `set_pixel` hors de l'image écrivait hors du tampon (corruption mémoire) | Pas de vérification des bornes dans Bitmap::setPixel | upstream | P1 | Corrigé (ignoré comme RGSS) |
| B14 | Infinite Fusion | Nom « L » saisi → « RedL » | Le champ de texte d'Essentials est prérempli avec le nom par défaut, et le clavier Switch ajoutait sa saisie à la suite | port | P3 | Corrigé : le clavier s'ouvre avec le texte du champ et le résultat le remplace, à valider |
| B15 | Infinite Fusion | Micro-gels aux changements de carte, gel ≈2,7 s avant l'écran de fusion | Décodage des tilesets (256×35968) et planches de sprites (1920×2784) ; le cache d'images décodées (64 Mo, 8 Mo par image) était trop petit | port | P3 | Cache porté à 512 Mo / 64 Mo par image, à valider |
| B16 | Infinite Fusion | Menu (A) : gel ≈2 s, lent en général | Trace (0c9d353 parent) : 600-800 ms par ouverture, ≈100 `Bitmap.new` (cadres de fenêtre : 1×1, 16×1...) et leurs `blt` à ≈5 ms par bitmap, via zink | port | P2 | Mesuré : `Bitmap.new` ≈5 ms × 95 par ouverture, mais réserve de textures OK (88 réutilisées sur 95, création 0 ms) : l'essentiel était la trace elle-même (une écriture SD de 2-4 ms par ligne). Trace bufferisée par image ; ressenti sans trace à confirmer |
| B17 | Infinite Fusion | Dialogues saccadés pendant la sauvegarde (≈1 s) | Écriture du fichier de sauvegarde lente sur la SD | port ? | P4 | À mesurer |
| B20 | Infinite Fusion | Freezes au début (≈7 s) et à chaque changement de zone (≈1,2 s) | Le jeu relit tout `Data/sprites/Sprite_Credits.csv` (6,6 Mo, 250 000 lignes) à chaque appel de `map_alt_sprite_letters_for_pokemon`, et `Encryption.xor` déchiffre ses données octet par octet en Ruby (≈1,9 s) | jeu | P2 | nx_compat.rb : recherche dans le CSV gardé en mémoire (un index complet coûtait ≈1 s sur PC, ≈10 s sur Switch : lancement très lent avec 500c366), vérifiée contre la méthode du jeu au premier appel ; XOR en C (`NX2.xor`, vérifié sur un échantillon), à valider |
| B22 | tous (gros jeux) | Démarrage très long (Infinite Fusion : 50 s, dont 33 s de « path cache ») et un accès SD perdu à chaque fichier lu | L'overlay de sauvegarde (dossier SD) est en tête du chemin de recherche PhysFS : chaque stat/ouverture d'un fichier du jeu demandait d'abord à la SD (≈1 ms par échec, 30 000 fichiers) | port | P1 | Overlay indexé (c655fa5) : démarrage 50 s → 12 s, validé. Reste 10,8 s de path cache : `ZIP_stat` lisait l'en-tête local de chaque fichier ; `switch/patches/physfs-zip-stat-noresolve.patch` (testé sur PC), à valider |
| B23 | Xenoverse (tout jeu en .mkxpz compressé avec des MP3) | Gel de 0,25 à 0,65 s à chaque musique lancée : entrée et fin de combat, défaite, retour sur la carte | Pour un MP3, libsndfile demande la taille du fichier en sautant à la fin, et mpg123 y va lire les tags ID3v1/APE : dans une entrée zip compressée (deflate), chaque saut à la fin décompresse tout le fichier (~80 ms par Mo). Taille prise dans l'archive (SDL_RWsize) et `MPG123_NO_PEEK_END` + `mpg123_set_filesize` (switch/patches/libsndfile-mp3-no-peek-end.patch). Vérifié sur PC : 0 saut à la fin au lieu de 2, décodage identique (aussi avec tag ID3v1) | upstream | P3 | **Validé sur console (4c7ed32)**. Les OGG (vorbisfile) cherchent aussi la fin à l'ouverture : peu de musiques OGG dans Xenoverse. Repaquer le .mkxpz sans compression évite tout ça |
| B24 | Xenoverse | Boîte « NoMethodError: undefined method `id' for an instance of Integer » en combat quand l'Orbe Vie se déclenche (067_PokeBattle_Battler.rb:3507, dans un PBDebug.log) | Ruby 1.8 avait Object#id (ancien nom d'object_id), retiré depuis : `.id` répond object_id pour les jeux Ruby 1.8 (method_missing, respond_to? inchangé) | port | P1 | **Validé sur console (8769627)** |
| B25 | Pokémon Uranium | Crash au lancement : SyntaxError « too short escaped multibyte character » dans 054:CJK Utilities | Regexps Ruby 1.8 écrites octet par octet pour l'UTF-8 (chinois, kana, hangul, pleine largeur) : Ruby 3 refuse l'une, et les autres (/n) auraient levé Encoding::CompatibilityError au premier message accentué (découpage des lignes de DrawText). Scripts réécrits au chargement (NXCompat.fix_script) : classes Unicode équivalentes. Vérifié sur PC : 261 scripts compilent, 3 modifiés, découpage correct avec accents/CJK ; Xenoverse et IF inchangés | port | P1 | Validé |
| B26 | Pokémon Uranium (tout .mkxpz sans entrées de dossiers) | Crash à l'écran de langue : « Failed to load the bitmap located at: Graphics/Pictures/languagebg.png », le fichier est pourtant dans l'archive | Notre patch ZIP_stat (B22) répondait « fichier » pour tout ce qui n'était pas résolu, y compris les dossiers que le zip n'a pas en propre (créés par PhysFS) : le cache des chemins ne descendait pas dedans. Dossiers exclus du raccourci. Vérifié sur PC sur Uranium.mkxpz (Graphics/Pictures : 657 entrées au lieu de 0) | port | P1 | Validé |
| B27 | Pokémon Uranium | Crash à l'écran de langue : « undefined method `critical' for class Thread » (WeakRef du cache d'images) | API Ruby 1.8 retirées : Thread.critical/critical= (aussi dans Audio), Array#nitems (boîtes du PC), Object#type et String#each (method_missing, jeux Ruby 1.8 seulement). Relevé dans les 261 scripts avant de corriger | port | P1 | Validé |
| B28 | Pokémon Uranium | Le jeu se lance mais aucune touche ne répond | Uranium remplace le module Input par ses propres scripts (clavier via user32 GetAsyncKeyState, manette via xinput1_3 XInputGetState) et n'appelle plus l'Input.update de mkxp-z. XInputGetState est simulé depuis la manette Switch (A/B/X/Y, L/R, ZL/ZR en gâchettes, +/- en Start/Back, sticks), et l'Input.update natif tourne une fois par frame depuis ce faux appel | port | P1 | Validé |
| B29 | Pokémon Uranium | Écran noir après l'écran titre (le jeu tourne dans sa boucle d'échec) ; traductions non chargées au choix de la langue | Deux écarts Ruby 1.8 : `file.read(1)[0]` (octet = Integer en 1.8, String en Ruby 3) dans la lecture de durée OGG, réécrit en `read(1).getbyte(0)` au chargement des scripts ; StringInput hérite d'IO, et Marshal.load de Ruby 3 lit un IO par getbyte (« uninitialized stream ») : getbyte lit dans la chaîne | port | P1 | Validé |
| B30 | Pokémon Uranium | Grosse baisse de fps à certains endroits de Moki Town (~35 fps au lieu de 60) | Le code du jeu, pas le dessin (logique 19 ms par image contre 5 ailleurs) : les interrupteurs script d'Essentials (`s:onEvent?`, `s:tsOff?("A")`…) recompilés par eval à chaque rafraîchissement des événements, ~90 fois par seconde. Chaque condition est compilée une seule fois puis réutilisée (tous les jeux Essentials) | port | P2 | Validé |
| B31 | Pokémon Uranium | Petit freeze (~0,3 s) en entrant dans Moki Town | Une fois par lancement, MapFactoryHelper.getMapDims d'Essentials charge en entier les 32 cartes reliées (2,8 Mo) pour lire leur taille. Largeur et hauteur lues directement dans les octets du fichier (vérifiées contre l'en-tête de la grille de tuiles, sinon méthode du jeu) ; identique sur les 273 cartes d'Uranium et 695 de Xenoverse | port | P3 | Validé (en partie : reste le chargement des images) |
| B32 | Pokémon Insurgence | Retour au menu après un bon début : « H-Mode7 library unavailable: stack level too deep », puis « exception reentered » | Insurgence enveloppe lui-même Win32API.new (`alias_method :mkxp_ffi_new, :new` dans sa classe singleton) : l'alias pointait sur l'interception de nx_compat, dont le super rappelait celle du jeu, sans fin. Rappelée depuis elle-même, l'interception construit l'objet directement ; le jeu voit alors l'erreur normale et conclut que H-Mode7 est absent (testé sur PC avec son script Platform) | port | P1 | Validé |
| B33 | Pokémon Insurgence | Retour au menu en appuyant sur Nouvelle partie : « HM7::Error: H-Mode7 library (./libhmode7.so) is not available » | Toute nouvelle partie passe par la carte de vol au-dessus de Torren (carte 689, taguée [HM7]), dessinée par la bibliothèque native H-Mode7 absente sur Switch. Sans elle, `Game_System#hm7=` reste à false : les 7 cartes [HM7] (vol au-dessus de Torren et Holon, Trône de l'Hégémon) s'affichent à plat, vue de dessus, au lieu de planter (« H-Mode7 map shown flat » dans mkxp.log). Un vrai rendu Mode 7 demanderait de réécrire la bibliothèque | port | P1 | Validé |
| B21 | Infinite Fusion | Son qui grésille, surtout en combat (pas sur Xenoverse) : les cris des Pokémon | Les BGM d'IF sont en MP3 (Xenoverse : OGG) : libsndfile décode en flottant et convertit en 16 bits sans écrêtage, les échantillons au-delà de 1,0 « débordent » (craquements). Les pistes cœurs/priorités/tampons n'étaient pas la cause | upstream | P2 | 5318aa8 : 6 cœurs autorisés (0x3f), cœur par défaut 1 ; le jeu est passé sur 0 mais l'audio n'a pas bougé (SDL n'appelle pas svcSetThreadPriority), sans effet. 4023b78 : threads répartis, grésillement toujours là (threads SDL en priorité 0x3B, l'audio partageait un cœur). c655fa5 : thread audio sur cœur réservé + priorité 0x2B, grésille toujours. Tampons SDL 2048 (sans effet visible : refresh toujours 50 Hz), décodeurs sur le cœur audio. `SFC_SET_CLIPPING` (6404648) : confirmé sur PC (ancientbattle.mp3 : 2262 sauts sans écrêtage, 0 avec) mais grésille encore, et le combat sauvage joue un OGG (même décodeur que Xenoverse). Cause réelle : les cris OGG très forts sont décodés par libsndfile (chargeur de bruitages Switch, soundemitter.cpp), dont le décodeur Vorbis retourne les échantillons qui dépassent (+32767 → -32767) en 16 bits et ignore SFC_SET_CLIPPING (vérifié sur PC : 56 claquements dans le cri d'Abomasnow, aucun avec vorbisfile). Corrigé : lecture en flottants, écrêtage par nous, seule la longueur réellement décodée est jouée (identique à vorbisfile à 1 près). Limiteur OpenAL gardé. **Validé sur console (3a35576)** |
| B19 | tous | Textures GPU jamais libérées pour les images chargées depuis un fichier (mémoire qui monte) | `Bitmap::releaseResources` n'appelle `texPool().release` que si l'image n'a plus de surface CPU ; une image chargée la garde | upstream | P2 | Corrigé (816e5fd), à valider ; réserve de textures 20 → 256 Mo, grosses textures non gardées |
| B18 | Infinite Fusion | Avance rapide (X) : comportement étrange | Le script « Spped Up » du jeu saute de vrais Graphics.update | jeu ? | P4 | Détails à demander |

## Checklist par jeu

À recopier pour chaque session.

```
JEU : ____________   build : ______   trace : on/off   date : ______
DÉMARRAGE   [ ] apparaît dans le picker   [ ] titre + musique   [ ] intro/vidéo   [ ] plein écran, image nette
NOUVELLE    [ ] saisie du nom   [ ] starter   [ ] 1er combat   [ ] textes lisibles (polices, débordements)
SAUVEGARDE  [ ] sauver   [ ] quitter (+)   [ ] relancer et charger   [ ] F12 (menu MOINS) puis charger
MENUS       [ ] équipe   [ ] sac   [ ] Pokédex   [ ] PC   [ ] options   [ ] carte
COMBAT      [ ] attaques/animations   [ ] météo   [ ] capture   [ ] évolution   [ ] changement de forme
MONDE       [ ] intérieur/extérieur   [ ] transitions   [ ] surf/vélo   [ ] météo   [ ] événements scriptés
SON         [ ] BGM   [ ] effets   [ ] fanfares (ME)   [ ] fondus   [ ] MIDI   [ ] crépitements ?
CONTRÔLES   [ ] boutons par défaut   [ ] menu MOINS (touche, assignation)   [ ] fonctions clavier/souris
PERFS       [ ] FPS carte ___   combat ___   menus ___   [ ] freezes > 0,5 s (où ?)   [ ] session > 1 h
ROBUSTESSE  [ ] HOME puis retour   [ ] veille puis reprise   [ ] quitter/relancer
NOTES (heure + endroit + photo) :
```
