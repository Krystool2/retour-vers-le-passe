#pragma once
// Our own texts (the quick menu, the film prompt) in the languages of Code Lyoko's disc: English, French, Spanish, Italian.
// The language is the game's (PS2_LANGUAGE: 1 English, 2 French, 3 Spanish, 5 Italian; any other one reads English, as the disc has
// no German). The texts are written in French in the code; tr() gives them in the player's language. Plain ASCII: the menu's letters.
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>

namespace lang {

inline int language() {
    static const int n = [] {
        const char *v = std::getenv("PS2_LANGUAGE");
        const int k = v ? std::atoi(v) : 2;
        return k == 2 || k == 3 || k == 5 ? k : 1;
    }();
    return n;
}

struct Words {
    const char *en, *es, *it;
};

inline const std::map<std::string, Words> &table() {
    static const std::map<std::string, Words> t = {
        {"oui", {"yes", "si", "si"}},
        {"non", {"no", "no", "no"}},
        {"Reprendre", {"Resume", "Continuar", "Riprendi"}},
        {"Sauvegarde rapide", {"Quick save", "Guardado rapido", "Salvataggio rapido"}},
        {"Chargement rapide", {"Quick load", "Carga rapida", "Caricamento rapido"}},
        {"Moteur graphique", {"Renderer", "Motor grafico", "Motore grafico"}},
        {"Moteur graphique: un seul dans ce programme", {"Renderer: only one in this build", "Motor grafico: solo uno en esta version", "Motore grafico: solo uno in questa versione"}},
        {"Filtre de l'image", {"Picture filter", "Filtro de imagen", "Filtro immagine"}},
        {"Filtre de l'image: indisponible", {"Picture filter: unavailable", "Filtro de imagen: no disponible", "Filtro immagine: non disponibile"}},
        {"Resolution", {"Resolution", "Resolucion", "Risoluzione"}},
        {" (lourd)", {" (heavy)", " (pesado)", " (pesante)"}},
        {"Textes et menus", {"Text and menus", "Textos y menus", "Testi e menu"}},
        {"Textes et menus: indisponible", {"Text and menus: unavailable", "Textos y menus: no disponible", "Testi e menu: non disponibile"}},
        {"doux", {"soft", "suave", "morbido"}},
        {"net", {"sharp", "nitido", "nitido"}},
        {"tres net", {"very sharp", "muy nitido", "molto nitido"}},
        {" au redemarrage", {" on restart", " al reiniciar", " al riavvio"}},
        {"Rogner les bords", {"Crop the edges", "Recortar bordes", "Ritaglia i bordi"}},
        {"Rogner les bords: indisponible", {"Crop the edges: unavailable", "Recortar bordes: no disponible", "Ritaglia i bordi: non disponibile"}},
        {"Format", {"Aspect ratio", "Formato", "Formato"}},
        {"Plein ecran", {"Full screen", "Pantalla completa", "Schermo intero"}},
        {"Synchro verticale", {"V-sync", "Sincr. vertical", "Sincr. verticale"}},
        {"Manette", {"Controller", "Mando", "Controller"}},
        {"automatique", {"automatic", "automatico", "automatico"}},
        {"clavier", {"keyboard", "teclado", "tastiera"}},
        {"Passer les films", {"Skip films", "Saltar videos", "Salta i filmati"}},
        {"maintenir 3 s", {"hold 3 s", "mantener 3 s", "tieni 3 s"}},
        {"un appui", {"one press", "una pulsacion", "una pressione"}},
        {"Films en 16:9", {"Films in 16:9", "Videos en 16:9", "Filmati in 16:9"}},
        {"4:3 d'origine", {"original 4:3", "4:3 original", "4:3 originale"}},
        {"recadres", {"cropped", "recortados", "ritagliati"}},
        {"etendus", {"extended", "ampliados", "estesi"}},
        {"Distance de vue", {"Draw distance", "Distancia", "Distanza visiva"}},
        {"d'origine", {"original", "original", "originale"}},
        {"Camera au stick droit", {"Right stick camera", "Camara con stick derecho", "Telecamera con levetta destra"}},
        {"Inverser haut / bas", {"Invert up / down", "Invertir arriba / abajo", "Inverti su / giu"}},
        {"Vitesse de la camera", {"Camera speed", "Velocidad de camara", "Velocita telecamera"}},
        {"Camera libre", {"Free camera", "Camara libre", "Telecamera libera"}},
        {"Personnages a la croix", {"Characters on the d-pad", "Personajes con la cruceta", "Personaggi con la croce"}},
        {"Codes de triche", {"Cheat codes", "Trucos", "Trucchi"}},
        {"Voir les touches", {"Show the keys", "Ver los controles", "Mostra i tasti"}},
        {"Changer les touches", {"Change the keys", "Cambiar los controles", "Cambia i tasti"}},
        {"Vraiment quitter ?  ", {"Really quit?  ", "Salir de verdad?  ", "Uscire davvero?  "}},
        {"Quitter le jeu", {"Quit the game", "Salir del juego", "Esci dal gioco"}},
        {"CHANGER LES TOUCHES", {"CHANGE THE KEYS", "CAMBIAR LOS CONTROLES", "CAMBIA I TASTI"}},
        {"Entree / clic : changer     ", {"Enter / click: change     ", "Intro / clic: cambiar     ", "Invio / clic: cambia     "}},
        {" : retour", {": back", ": volver", ": indietro"}},
        {"Reservees : F1 F2 F5 F6 F7 F8 F9 F11", {"Reserved: F1 F2 F5 F6 F7 F8 F9 F11", "Reservadas: F1 F2 F5 F6 F7 F8 F9 F11", "Riservati: F1 F2 F5 F6 F7 F8 F9 F11"}},
        {"Appuie sur une touche... (Echap : annuler)", {"Press a key... (Esc: cancel)", "Pulsa una tecla... (Esc: cancelar)", "Premi un tasto... (Esc: annulla)"}},
        {"Vraiment remettre les touches d'origine ?", {"Really restore the original keys?", "Restaurar los controles originales?", "Ripristinare davvero i tasti originali?"}},
        {"Remettre les touches d'origine", {"Restore the original keys", "Restaurar los controles originales", "Ripristina i tasti originali"}},
        {"Retour", {"Back", "Volver", "Indietro"}},
        {"CODES DE TRICHE", {"CHEAT CODES", "TRUCOS", "TRUCCHI"}},
        {" : OK    Gauche / droite : changer    ", {": OK    Left / right: change    ", ": OK    Izquierda / derecha: cambiar    ", ": OK    Sinistra / destra: cambia    "}},
        {"Dommages accrus", {"More damage", "Mas dano", "Danni aumentati"}},
        {"Vitesse acceleree", {"Faster speed", "Velocidad aumentada", "Velocita aumentata"}},
        {"Energie infinie", {"Infinite energy", "Energia infinita", "Energia infinita"}},
        {"Configuration des touches", {"Button layout", "Configuracion de botones", "Configurazione tasti"}},
        {"Gagner 900 000 points", {"Get 900,000 points", "Ganar 900.000 puntos", "Ottieni 900.000 punti"}},
        {"Debloquer tous les bonus", {"Unlock all bonuses", "Desbloquear todos los extras", "Sblocca tutti i bonus"}},
        {"Debloquer tous les goodies", {"Unlock all goodies", "Desbloquear todos los goodies", "Sblocca tutti i goodies"}},
        {"Debloquer toutes les specialites", {"Unlock all specialities", "Desbloquear todas las especialidades", "Sblocca tutte le specialita"}},
        {"En attente : se fait dans un niveau, a l'usine ou sur l'ordinateur.", {"Waiting: happens in a level, at the factory or on the computer.", "En espera: se hace en un nivel, en la fabrica o en el ordenador.", "In attesa: avviene in un livello, alla fabbrica o al computer."}},
        {"OPTIONS  -  le jeu est en pause", {"OPTIONS  -  the game is paused", "OPCIONES  -  el juego esta en pausa", "OPZIONI  -  il gioco e in pausa"}},
        {"Logiciel libre, GPL-3.0-or-later, sans garantie", {"Free software, GPL-3.0-or-later, no warranty", "Software libre, GPL-3.0-or-later, sin garantia", "Software libero, GPL-3.0-or-later, senza garanzia"}},
        {"PASSER", {"SKIP", "SALTAR", "SALTA"}},
        {"Croix", {"Cross", "Cruz", "Croce"}},
        {"Rond", {"Circle", "Circulo", "Cerchio"}},
        {"Entree", {"Enter", "Intro", "Invio"}},
        {"Echap", {"Esc", "Esc", "Esc"}},
        {"Clic gauche", {"Left click", "Clic izquierdo", "Clic sinistro"}},
        {"Clic droit", {"Right click", "Clic derecho", "Clic destro"}},
        {"Clic milieu", {"Middle click", "Clic central", "Clic centrale"}},
        {"ancien", {"old", "antiguo", "vecchio"}},
        {"OPTIONS AVANCEES", {"ADVANCED OPTIONS", "OPCIONES AVANZADAS", "OPZIONI AVANZATE"}},
        {"Choisir", {"Select", "Elegir", "Scegli"}},
        {"AVANCEES", {"ADVANCED", "AVANZADAS", "AVANZATE"}},
        {"REPRENDRE", {"RESUME", "CONTINUAR", "RIPRENDI"}},
        {"REGLAGES PC", {"PC SETTINGS", "AJUSTES DE PC", "IMPOSTAZIONI PC"}},
        {"AFFICHAGE ET GRAPHISMES", {"DISPLAY AND GRAPHICS", "PANTALLA Y GRAFICOS", "SCHERMO E GRAFICA"}},
        {"COMMANDES ET TOUCHES", {"CONTROLS AND KEYS", "CONTROLES Y TECLAS", "COMANDI E TASTI"}},
        {"SON", {"SOUND", "SONIDO", "AUDIO"}},
        {"JEU ET TRICHES", {"GAME AND CHEATS", "JUEGO Y TRUCOS", "GIOCO E TRUCCHI"}},
        {"Volume", {"Volume", "Volumen", "Volume"}},
        {"coupe", {"off", "apagado", "spento"}},
        {"Retablir les reglages par defaut", {"Restore the default settings", "Restablecer los ajustes", "Ripristina le impostazioni"}},
        {"Vraiment tout remettre ?  ", {"Really restore them?  ", "Restablecer de verdad?  ", "Ripristinare davvero?  "}},
        {"Format d'image", {"Aspect ratio", "Formato de imagen", "Formato immagine"}},
        {"Resolution interne", {"Internal resolution", "Resolucion interna", "Risoluzione interna"}},
        {"IMAGE", {"PICTURE", "IMAGEN", "IMMAGINE"}},
        {"RENDU", {"RENDERING", "RENDERIZADO", "RENDERING"}},
        {"CINEMATIQUES", {"FILMS", "VIDEOS", "FILMATI"}},
        {"CAMERA", {"CAMERA", "CAMARA", "TELECAMERA"}},
        {"COMMANDES", {"CONTROLS", "CONTROLES", "COMANDI"}},
        {"Jouer a la souris", {"Play with the mouse", "Jugar con el raton", "Gioca con il mouse"}},
        {"Jouer a la souris: au clavier seulement", {"Play with the mouse: keyboard only", "Jugar con el raton: solo con teclado", "Gioca con il mouse: solo con tastiera"}},
        {"Croix directionnelle haut", {"D-pad Up", "Cruceta arriba", "Croce su"}},
        {"Croix directionnelle bas", {"D-pad Down", "Cruceta abajo", "Croce giu"}},
        {"Croix directionnelle gauche", {"D-pad Left", "Cruceta izquierda", "Croce sinistra"}},
        {"Croix directionnelle droite", {"D-pad Right", "Cruceta derecha", "Croce destra"}},
        {"Stick gauche haut", {"Left stick Up", "Stick izquierdo arriba", "Levetta sinistra su"}},
        {"Stick gauche bas", {"Left stick Down", "Stick izquierdo abajo", "Levetta sinistra giu"}},
        {"Stick gauche gauche", {"Left stick Left", "Stick izquierdo izquierda", "Levetta sinistra sinistra"}},
        {"Stick gauche droite", {"Left stick Right", "Stick izquierdo derecha", "Levetta sinistra destra"}},
        {"Stick droit haut", {"Right stick Up", "Stick derecho arriba", "Levetta destra su"}},
        {"Stick droit bas", {"Right stick Down", "Stick derecho abajo", "Levetta destra giu"}},
        {"Stick droit gauche", {"Right stick Left", "Stick derecho izquierda", "Levetta destra sinistra"}},
        {"Stick droit droite", {"Right stick Right", "Stick derecho derecha", "Levetta destra destra"}},
        {"Carre", {"Square", "Cuadrado", "Quadrato"}},
        {"Triangle", {"Triangle", "Triangulo", "Triangolo"}},
        {"Esquive", {"Dodge", "Esquivar", "Schivata"}},
        {"Camera libre (L3 + R3)", {"Free camera (L3 + R3)", "Camara libre (L3 + R3)", "Telecamera libera (L3 + R3)"}},
        {"Souris : valider, tirer", {"Mouse: OK, shoot", "Raton: aceptar, disparar", "Mouse: conferma, spara"}},
        {"Souris : retour, viser", {"Mouse: back, aim", "Raton: volver, apuntar", "Mouse: indietro, mira"}},
        {"Demande : ", {"Asked: ", "Pedido: ", "Richiesto: "}},
        {"900 000 points", {"900,000 points", "900.000 puntos", "900.000 punti"}},
        {"tous les bonus", {"all bonuses", "todos los extras", "tutti i bonus"}},
        {"tous les goodies", {"all goodies", "todos los goodies", "tutti i goodies"}},
        {"toutes les specialites", {"all specialities", "todas las especialidades", "tutte le specialita"}},
        {". Se fait dans un niveau, a l'usine ou sur l'ordinateur.", {". Happens in a level, at the factory or on the computer.", ". Se hace en un nivel, en la fabrica o en el ordenador.", ". Avviene in un livello, alla fabbrica o al computer."}},
        {"Touches : la configuration choisie sert des la reprise.", {"Buttons: the chosen layout applies when you resume.", "Botones: la configuracion elegida se aplica al continuar.", "Tasti: la configurazione scelta vale alla ripresa."}},
    };
    return t;
}

// the French text in the player's language (itself when French, or when the table does not know it)
inline const char *tr(const char *french) {
    const int l = language();
    if (l == 2) return french;
    const auto it = table().find(french);
    if (it == table().end()) return french;
    return l == 3 ? it->second.es : l == 5 ? it->second.it : it->second.en;
}

}  // namespace lang
