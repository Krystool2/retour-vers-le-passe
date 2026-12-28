# Retour vers le Passé

> Ce dépôt part de [ps2-native-recomp](https://github.com/exoteric33/ps2-native-recomp) ; sa documentation d'origine est dans [README-ps2-native-recomp.md](README-ps2-native-recomp.md).

Un lanceur pour jouer à **Code Lyoko : Plongez vers l'infini** (PS2, version PAL SLES-55172) en natif sur Windows, macOS et Linux, grâce à la recompilation statique de [ps2-native-recomp](https://github.com/exoteric33/ps2-native-recomp).

Le projet ne contient **aucune donnée du jeu** : ni image disque, ni fichier du jeu, ni code généré à partir du jeu, ni texture, ni vidéo. Chaque joueur ajoute l'image de **son propre disque**, et le lanceur reconstruit le jeu sur sa machine.

## Nouveautés par rapport à la version PS2

- 60 images par seconde (ou 50 Hz d'origine), affichage en 16:9, haute résolution (moteur graphique PCSX2, Vulkan / Metal)
- Packs de textures (remplacement et agrandissement), cinématiques agrandies, recadrées en 16:9 ou étendues avec des bords flous
- Vidéos de transition et images de chargement, comme sur Wii ; plus jamais l'image du jeu figée pendant un chargement
- Jeu à la souris inspiré de la Wii (code écrit pour ce projet) :
  - un curseur à l'école, à l'usine, dans l'ordinateur de Jérémie et dans les menus ;
  - clic droit maintenu pour viser, viseur rouge sur la cible, clic gauche pour tirer ;
  - Holomap : le nom du territoire survolé s'affiche, un clic l'ouvre, les bords de l'écran font tourner et monter la carte ;
  - Navskid dirigé au curseur, souris secouée pour se libérer
- Icônes des boutons selon la manette (clavier, Xbox, PlayStation, Nintendo, Steam Deck) et selon les touches choisies
- Touches du clavier et de la souris modifiables, noms des touches en français quand le jeu est en français
- « Options avancées » dans le menu pause, avec l'apparence du jeu : caméra libre, distance d'affichage, codes de triche de la version Wii, et plus
- Cinématiques : un appui affiche « Passer », le bouton affiché les passe (ou appui long de 3 secondes, au choix)
- Sauvegarde et chargement rapides (F5, F8)
- Le lanceur copie le disque depuis un lecteur de DVD (ou prend une image .iso / .chd) et se met à jour depuis ce dépôt (bouton « Mettre à jour »)
- Textes ajoutés disponibles dans les quatre langues du disque (français, anglais, espagnol, italien)

## Utilisation

1. Téléchargez le lanceur pour votre système.
2. Ouvrez-le et choisissez l'image ISO de votre disque.
3. Cliquez sur **Construire** (une seule fois, quelques minutes à quelques dizaines de minutes), puis sur **Jouer**.

Les outils du lanceur permettent d'extraire les textures et les cinématiques de votre disque, puis de les agrandir.

## Crédits et outils

**Christophe Generoso-Minoret, alias Krystool** : idée, direction du projet, tests et choix de ce qui devait être fait.


- **ps2-native-recomp** par exoteric33 : la recompilation statique PS2 sur laquelle tout repose
- **PCSX2** (GS, GPL-3.0) : le moteur graphique
- **SDL2** (zlib) : fenêtre, son, clavier et manettes
- **stb_image** et **stb_truetype** de Sean Barrett (domaine public)
- **Orbitron** et **Rajdhani** (SIL Open Font License 1.1) : les polices du lanceur
- **Free Prompts** de MrBreakfast (CC0) : les icônes des boutons
- **FFmpeg** : découpe et encodage des cinématiques
- **Real-CUGAN** (realcugan-ncnn-vulkan, par nihui) : agrandissement des cinématiques
- **Upscayl** : agrandissement des textures

Ce projet a été développé avec l'aide de **Claude**, l'assistant de programmation IA d'Anthropic.

## Licence

GPL-3.0-or-later, comme ps2-native-recomp. Code Lyoko est une marque de ses ayants droit ; ce projet n'est ni affilié ni approuvé par eux. Jouez avec votre propre copie du jeu.
