#include "translations.hpp"
#include "number_text.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <mutex>
#include <unordered_map>
#include <utility>

namespace vkPost
{
    namespace
    {
        // es, pt, fr, de, it (the order of languages() after "en")
        using Translations = std::array<const char*, 5>;

        // The texts of the menu and the on-screen messages. Only Latin-1's letters: the menu's font has those.
        const std::unordered_map<std::string, Translations>& table()
        {
            static const std::unordered_map<std::string, Translations> texts = {
                // the settings menu
                {"vkPost settings",
                 {"Ajustes de vkPost", "Configurações do vkPost", "Réglages de vkPost", "vkPost-Einstellungen", "Impostazioni di vkPost"}},
                {"%1 not saved", {"%1 sin guardar", "%1 não salvas", "%1 non enregistrés", "%1 nicht gespeichert", "%1 non salvate"}},
                {"The effects in use have no settings",
                 {"Los efectos en uso no tienen ajustes",
                  "Os efeitos em uso não têm configurações",
                  "Les effets utilisés n'ont pas de réglages",
                  "Die verwendeten Effekte haben keine Einstellungen",
                  "Gli effetti in uso non hanno impostazioni"}},
                {"Up/Down: select   Left/Right: change (Shift: x10)",
                 {"Arriba/Abajo: elegir   Izq./Der.: cambiar (Mayús: x10)",
                  "Cima/Baixo: escolher   Esq./Dir.: mudar (Shift: x10)",
                  "Haut/Bas : choisir   Gauche/Droite : changer (Maj : x10)",
                  "Hoch/Runter: wählen   Links/Rechts: ändern (Umschalt: x10)",
                  "Su/Giù: scegli   Sinistra/Destra: cambia (Maiusc: x10)"}},
                {"PgUp/PgDn: effect   Backspace: default",
                 {"RePág/AvPág: efecto   Retroceso: por defecto",
                  "PgUp/PgDn: efeito   Backspace: padrão",
                  "PgPréc/PgSuiv : effet   Retour : par défaut",
                  "Bild auf/ab: Effekt   Rücktaste: Standard",
                  "PagSu/PagGiù: effetto   Backspace: predefinito"}},
                {"Mouse: click selects, again +, right click -",
                 {"Ratón: clic elige, otra vez +, clic derecho -",
                  "Mouse: clique escolhe, de novo +, clique direito -",
                  "Souris : clic choisit, encore +, clic droit -",
                  "Maus: Klick wählt, nochmal +, Rechtsklick -",
                  "Mouse: clic sceglie, di nuovo +, clic destro -"}},
                {"Enter (or click here): save   menu key: close",
                 {"Intro (o clic aquí): guardar   tecla del menú: cerrar",
                  "Enter (ou clique aqui): salvar   tecla do menu: fechar",
                  "Entrée (ou clic ici) : enregistrer   touche du menu : fermer",
                  "Enter (oder hier klicken): speichern   Menütaste: schließen",
                  "Invio (o clic qui): salva   tasto del menu: chiudi"}},
                {"%1: from the next start of the game on",
                 {"%1: desde el próximo inicio del juego",
                  "%1: a partir do próximo início do jogo",
                  "%1 : à partir du prochain démarrage du jeu",
                  "%1: ab dem nächsten Start des Spiels",
                  "%1: dal prossimo avvio del gioco"}},
                {"+ add", {"+ añadir", "+ adicionar", "+ ajouter", "+ hinzufügen", "+ aggiungi"}},
                {"Left/Right move, Backspace removes",
                 {"Izq./Der. mueve, Retroceso quita",
                  "Esq./Dir. move, Backspace remove",
                  "Gauche/Droite déplace, Retour retire",
                  "Links/Rechts verschiebt, Rücktaste entfernt",
                  "Sinistra/Destra sposta, Backspace rimuove"}},
                {"the order of the effects: Left and Right (D-pad) move it, Backspace (Y) takes it out; Enter (Start) saves",
                 {"el orden de los efectos: Izquierda y Derecha (cruceta) lo mueven, Retroceso (Y) lo quita; Intro (Start) guarda",
                  "a ordem dos efeitos: Esquerda e Direita (direcional) o movem, Backspace (Y) o remove; Enter (Start) salva",
                  "l'ordre des effets : Gauche et Droite (croix) le déplacent, Retour (Y) le retire ; Entrée (Start) enregistre",
                  "die Reihenfolge der Effekte: Links und Rechts (Steuerkreuz) verschieben ihn, die Rücktaste (Y) entfernt ihn; Enter (Start) "
                  "speichert",
                  "l'ordine degli effetti: Sinistra e Destra (croce direzionale) lo spostano, Backspace (Y) lo rimuove; Invio (Start) salva"}},
                {"Left and Right (Shift: ten at a time) pick an effect or an installed ReShade shader, Enter (Start) or a click adds it",
                 {"Izquierda y Derecha (Mayús: de diez en diez) eligen un efecto o un shader de ReShade instalado, Intro (Start) o un clic lo añade",
                  "Esquerda e Direita (Shift: de dez em dez) escolhem um efeito ou um shader do ReShade instalado, Enter (Start) ou um clique o "
                  "adiciona",
                  "Gauche et Droite (Maj : dix à la fois) choisissent un effet ou un shader ReShade installé, Entrée (Start) ou un clic l'ajoute",
                  "Links und Rechts (Umschalt: zehn auf einmal) wählen einen Effekt oder einen installierten ReShade-Shader, Enter (Start) oder "
                  "ein Klick fügt ihn hinzu",
                  "Sinistra e Destra (Maiusc: dieci alla volta) scelgono un effetto o uno shader ReShade installato, Invio (Start) o un clic lo "
                  "aggiunge"}},
                {"no changed settings to save",
                 {"no hay ajustes cambiados que guardar",
                  "nenhuma configuração alterada para salvar",
                  "aucun réglage modifié à enregistrer",
                  "keine geänderten Einstellungen zum Speichern",
                  "nessuna impostazione modificata da salvare"}},
                {"saved 1 setting to %1",
                 {"1 ajuste guardado en %1",
                  "1 configuração salva em %1",
                  "1 réglage enregistré dans %1",
                  "1 Einstellung in %1 gespeichert",
                  "1 impostazione salvata in %1"}},
                {"saved %1 settings to %2",
                 {"%1 ajustes guardados en %2",
                  "%1 configurações salvas em %2",
                  "%1 réglages enregistrés dans %2",
                  "%1 Einstellungen in %2 gespeichert",
                  "%1 impostazioni salvate in %2"}},
                {"couldn't save: %1",
                 {"no se pudo guardar: %1",
                  "não foi possível salvar: %1",
                  "impossible d'enregistrer : %1",
                  "konnte nicht speichern: %1",
                  "impossibile salvare: %1"}},
                {"%1 back to its default",
                 {"%1 vuelve a su valor por defecto",
                  "%1 voltou ao padrão",
                  "%1 revient à sa valeur par défaut",
                  "%1 wieder auf dem Standardwert",
                  "%1 torna al valore predefinito"}},
                {"added %1", {"añadido %1", "%1 adicionado", "%1 ajouté", "%1 hinzugefügt", "aggiunto %1"}},
                {"%1 moved up", {"%1 sube", "%1 subiu", "%1 monte", "%1 nach oben", "%1 spostato su"}},
                {"%1 moved down", {"%1 baja", "%1 desceu", "%1 descend", "%1 nach unten", "%1 spostato giù"}},
                {"removed %1", {"quitado %1", "%1 removido", "%1 retiré", "%1 entfernt", "rimosso %1"}},
                // the hud effect's areas
                {"shows the HUD in red; next to the menu, two left clicks mark an area as HUD, two right clicks as not HUD",
                 {"muestra el HUD en rojo; junto al menú, dos clics izquierdos marcan una zona como HUD, dos derechos como no HUD", "mostra o HUD em vermelho; ao lado do menu, dois cliques esquerdos marcam uma área como HUD, dois direitos como não HUD", "montre le HUD en rouge ; à côté du menu, deux clics gauches marquent une zone comme HUD, deux clics droits comme hors HUD", "zeigt das HUD in Rot; neben dem Menü markieren zwei Linksklicks einen Bereich als HUD, zwei Rechtsklicks als kein HUD", "mostra l'HUD in rosso; accanto al menu, due clic sinistri segnano un'area come HUD, due destri come non HUD"}},
                {"the area is gone",
                 {"zona quitada", "área removida", "zone retirée", "Bereich entfernt", "area rimossa"}},
                {"not HUD: now a right click on the opposite corner",
                 {"no HUD: ahora un clic derecho en la esquina opuesta", "não HUD: agora um clique direito no canto oposto", "hors HUD : maintenant un clic droit sur le coin opposé", "kein HUD: jetzt ein Rechtsklick auf die gegenüberliegende Ecke", "non HUD: ora un clic destro sull'angolo opposto"}},
                {"HUD: now a left click on the opposite corner",
                 {"HUD: ahora un clic izquierdo en la esquina opuesta", "HUD: agora um clique esquerdo no canto oposto", "HUD : maintenant un clic gauche sur le coin opposé", "HUD: jetzt ein Linksklick auf die gegenüberliegende Ecke", "HUD: ora un clic sinistro sull'angolo opposto"}},
                {"too small for an area",
                 {"demasiado pequeña para una zona", "pequena demais para uma área", "trop petit pour une zone", "zu klein für einen Bereich", "troppo piccola per un'area"}},
                {"marked as not HUD",
                 {"marcada como no HUD", "marcada como não HUD", "marquée comme hors HUD", "als kein HUD markiert", "segnata come non HUD"}},
                {"marked as HUD",
                 {"marcada como HUD", "marcada como HUD", "marquée comme HUD", "als HUD markiert", "segnata come HUD"}},
                // the HDR calibration
                {"HDR calibration: raise hdrScreenPeak until the small squares disappear into the square around them. Turn the screen's dynamic "
                 "tone mapping off first.",
                 {"Calibración HDR: sube hdrScreenPeak hasta que los cuadrados pequeños desaparezcan en el cuadrado que los rodea. Apaga antes el "
                  "mapeo de tonos dinámico de la pantalla.",
                  "Calibração HDR: aumente hdrScreenPeak até os quadrados pequenos sumirem no quadrado em volta deles. Desligue antes o mapeamento "
                  "de tons dinâmico da tela.",
                  "Calibrage HDR : augmentez hdrScreenPeak jusqu'à ce que les petits carrés disparaissent dans le carré qui les entoure. Désactivez "
                  "d'abord le tone mapping dynamique de l'écran.",
                  "HDR-Kalibrierung: hdrScreenPeak erhöhen, bis die kleinen Quadrate im Quadrat um sie herum verschwinden. Vorher das dynamische "
                  "Tone Mapping des Bildschirms ausschalten.",
                  "Calibrazione HDR: alza hdrScreenPeak finché i quadrati piccoli spariscono nel quadrato intorno a loro. Prima spegni il tone "
                  "mapping dinamico dello schermo."}},
                {"HDR calibration: set hdrScreenPaperWhite to how bright a white page should be, the gray bars as in SDR apps",
                 {"Calibración HDR: ajusta hdrScreenPaperWhite al brillo que debe tener una página blanca, con las barras grises como en las apps "
                  "SDR",
                  "Calibração HDR: ajuste hdrScreenPaperWhite ao brilho que uma página branca deve ter, com as barras cinza como em apps SDR",
                  "Calibrage HDR : réglez hdrScreenPaperWhite sur la luminosité d'une page blanche, les barres grises comme dans les applis SDR",
                  "HDR-Kalibrierung: hdrScreenPaperWhite auf die Helligkeit einer weißen Seite stellen, die grauen Balken wie in SDR-Apps",
                  "Calibrazione HDR: imposta hdrScreenPaperWhite alla luminosità che deve avere una pagina bianca, con le barre grigie come nelle "
                  "app SDR"}},
                {"the HDR calibration needs an HDR picture: an HDR game, or autohdr in the effects",
                 {"la calibración HDR necesita una imagen HDR: un juego HDR, o autohdr en los efectos",
                  "a calibração HDR precisa de uma imagem HDR: um jogo HDR, ou autohdr nos efeitos",
                  "le calibrage HDR a besoin d'une image HDR : un jeu HDR, ou autohdr dans les effets",
                  "die HDR-Kalibrierung braucht ein HDR-Bild: ein HDR-Spiel oder autohdr in den Effekten",
                  "la calibrazione HDR richiede un'immagine HDR: un gioco HDR, o autohdr negli effetti"}},
                // on-screen messages
                {"performance mode", {"modo rendimiento", "modo desempenho", "mode performance", "Leistungsmodus", "modalità prestazioni"}},
                {"effects on", {"efectos activados", "efeitos ligados", "effets activés", "Effekte an", "effetti attivi"}},
                {"effects off", {"efectos desactivados", "efeitos desligados", "effets désactivés", "Effekte aus", "effetti disattivati"}},
                {"before/after view on",
                 {"vista antes/después activada",
                  "visão antes/depois ligada",
                  "vue avant/après activée",
                  "Vorher/Nachher-Ansicht an",
                  "vista prima/dopo attiva"}},
                {"before/after view off",
                 {"vista antes/después desactivada",
                  "visão antes/depois desligada",
                  "vue avant/après désactivée",
                  "Vorher/Nachher-Ansicht aus",
                  "vista prima/dopo disattivata"}},
                {"GPU times on",
                 {"tiempos de GPU activados", "tempos da GPU ligados", "temps GPU affichés", "GPU-Zeiten an", "tempi della GPU attivi"}},
                {"GPU times off",
                 {"tiempos de GPU desactivados", "tempos da GPU desligados", "temps GPU masqués", "GPU-Zeiten aus", "tempi della GPU disattivati"}},
                {"config reloaded",
                 {"configuración recargada",
                  "configuração recarregada",
                  "configuration rechargée",
                  "Konfiguration neu geladen",
                  "configurazione ricaricata"}},
                {"preset %1", {"preajuste %1", "predefinição %1", "préréglage %1", "Voreinstellung %1", "preset %1"}},
                {"default", {"predeterminado", "padrão", "par défaut", "Standard", "predefinito"}},
                {"settings applied",
                 {"ajustes aplicados", "configurações aplicadas", "réglages appliqués", "Einstellungen übernommen", "impostazioni applicate"}},
                {"no effects", {"sin efectos", "sem efeitos", "aucun effet", "keine Effekte", "nessun effetto"}},
                {"screenshot saved: %1",
                 {"captura guardada: %1", "captura salva: %1", "capture enregistrée : %1", "Screenshot gespeichert: %1", "screenshot salvato: %1"}},
                {"screenshot copied to the clipboard",
                 {"captura copiada al portapapeles",
                  "captura copiada para a área de transferência",
                  "capture copiée dans le presse-papiers",
                  "Screenshot in die Zwischenablage kopiert",
                  "screenshot copiato negli appunti"}},
                {"original", {"original", "original", "original", "Original", "originale"}},
            };
            return texts;
        }

        std::mutex  languageMutex;
        std::string current = "en";

        // "de_DE.UTF-8" -> "de"
        std::string codeOf(std::string locale)
        {
            locale = locale.substr(0, locale.find_first_of("_-.@"));
            locale = lowerCase(locale);
            return locale;
        }
    } // namespace

    std::vector<std::pair<std::string, std::vector<std::string>>> allTranslations()
    {
        std::vector<std::pair<std::string, std::vector<std::string>>> all;
        for (const auto& [english, translated] : table())
            all.push_back({english, std::vector<std::string>(translated.begin(), translated.end())});
        return all;
    }

    const std::vector<std::string>& languages()
    {
        static const std::vector<std::string> codes = {"en", "es", "pt", "fr", "de", "it"};
        return codes;
    }

    void setLanguage(const std::string& setting)
    {
        std::string code = codeOf(setting);
        if (code.empty() || code == "auto")
        {
            code = "en";
            for (const char* variable : {"LC_ALL", "LC_MESSAGES", "LANG"})
            {
                const char* value = std::getenv(variable);
                if (value && *value)
                {
                    code = codeOf(value);
                    break;
                }
            }
        }
        if (std::find(languages().begin(), languages().end(), code) == languages().end())
            code = "en"; // also C and POSIX
        std::lock_guard<std::mutex> lock(languageMutex);
        current = code;
    }

    std::string language()
    {
        std::lock_guard<std::mutex> lock(languageMutex);
        return current;
    }

    std::string tr(const std::string& english, const std::vector<std::string>& args)
    {
        std::string text = english;
        {
            std::lock_guard<std::mutex> lock(languageMutex);
            const auto&                 codes = languages();
            const size_t                index = size_t(std::find(codes.begin(), codes.end(), current) - codes.begin());
            if (index > 0 && index < codes.size())
            {
                auto it = table().find(english);
                if (it != table().end())
                    text = it->second[index - 1];
            }
        }
        // %1 to %9 in one pass: an argument's own text (a path with %2 in it) stays as it is
        std::string result;
        result.reserve(text.size());
        for (size_t at = 0; at < text.size(); at++)
        {
            const char next = at + 1 < text.size() ? text[at + 1] : '\0';
            if (text[at] == '%' && next >= '1' && next <= '9' && size_t(next - '1') < args.size())
            {
                result += args[size_t(next - '1')];
                at++;
            }
            else
                result += text[at];
        }
        return result;
    }

    namespace
    {
        // the end of the character at at, as the overlay draws characters (layoutText in pixels.cpp): a UTF-8 lead byte
        // with the continuation bytes that follow it (up to what it announces), else one byte, also a stray continuation
        // byte (a shader's Latin-1 text), which the overlay shows as ?
        size_t characterEnd(const std::string& text, size_t at)
        {
            const unsigned char lead = static_cast<unsigned char>(text[at]);
            const size_t        more = lead >= 0xF0 ? 3 : lead >= 0xE0 ? 2 : lead >= 0xC0 ? 1 : 0;
            size_t              end  = at + 1;
            for (size_t k = 0; k < more && end < text.size() && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80; k++)
                end++;
            return end;
        }
    } // namespace

    size_t textLength(const std::string& text)
    {
        size_t length = 0;
        for (size_t at = 0; at < text.size(); at = characterEnd(text, at))
            length++;
        return length;
    }

    std::string fitText(const std::string& text, size_t length)
    {
        const size_t current = textLength(text);
        if (current <= length)
            return text + std::string(length - current, ' ');
        // cut after length - 3 characters, with "..."
        const size_t keep = length > 3 ? length - 3 : 0;
        size_t       end = 0, count = 0;
        while (end < text.size() && count < keep)
        {
            end = characterEnd(text, end);
            count++;
        }
        return text.substr(0, end) + std::string(std::min<size_t>(3, length), '.');
    }

    std::vector<std::string> wrapText(const std::string& text, size_t columns)
    {
        std::vector<std::string> lines;
        std::string              line, word;
        auto                     flushWord = [&] {
            if (word.empty())
                return;
            if (!line.empty() && textLength(line) + 1 + textLength(word) > columns)
            {
                lines.push_back(line);
                line.clear();
            }
            line += (line.empty() ? "" : " ") + word;
            word.clear();
        };
        for (char c : text)
        {
            if (c == ' ' || c == '\n')
            {
                flushWord();
                if (c == '\n')
                {
                    lines.push_back(line);
                    line.clear();
                }
            }
            else
                word += c;
        }
        flushWord();
        if (!line.empty() || lines.empty())
            lines.push_back(line);
        return lines;
    }
} // namespace vkPost
