#pragma once

#include "ui/language.hpp"

// Every text of the UI, English first, then Italian (ADR-0010). docs/ui/spec.md has the words to
// use. Names of visuals, authors, and license texts are data and not here.
namespace spectrae::ui::words {

// Pools, library chips, and TV rows. In Italian they agree with "visual", a masculine noun.
inline constexpr Phrase kEverything{"Everything", "Tutti"};
inline constexpr Phrase kAll{"All", "Tutti"};
inline constexpr Phrase kLiked{"Liked", "Mi piace"};
inline constexpr Phrase kCalm{"Calm", "Calmi"};
inline constexpr Phrase kFlow{"Flow", "Fluidi"};
inline constexpr Phrase kWild{"Wild", "Scatenati"};
inline constexpr Phrase kHidden{"Hidden", "Nascosti"};

// The controls.
inline constexpr Phrase kLike{"Like", "Mi piace"};
inline constexpr Phrase kRemoveLike{"Remove like", "Togli Mi piace"};
inline constexpr Phrase kHide{"Never show this preset again", "Non mostrare più questo visual"};
inline constexpr Phrase kLibrary{"Library", "Libreria"};
inline constexpr Phrase kPreviousVisual{"Previous visual", "Visual precedente"};
inline constexpr Phrase kNextVisual{"Next visual", "Visual successivo"};
inline constexpr Phrase kStayOnVisual{"Stay on this visual", "Resta su questo visual"};
inline constexpr Phrase kStopStaying{"Stop staying", "Riprendi a cambiare visual"};
inline constexpr Phrase kStaying{"Staying", "Fermo"};
inline constexpr Phrase kMore{"More", "Altro"};
inline constexpr Phrase kFullScreen{"Full screen", "Schermo intero"};
inline constexpr Phrase kLeaveFullScreen{"Leave full screen", "Esci da schermo intero"};
inline constexpr Phrase kMusic{"Music", "Musica"};
inline constexpr Phrase kPreviousSong{"Previous song", "Brano precedente"};
inline constexpr Phrase kNextSong{"Next song", "Brano successivo"};
inline constexpr Phrase kPlayMusic{"Play music", "Riproduci la musica"};
inline constexpr Phrase kPauseMusic{"Pause music", "Metti in pausa la musica"};
inline constexpr Phrase kPlayOrPauseMusic{"Play or pause music",
                                          "Riproduci o metti in pausa la musica"};
inline constexpr Phrase kPlaysNext{"What plays next: {0}", "Prossimi visual: {0}"};
inline constexpr Phrase kPlaysNextStaying{"What plays next: {0}, staying",
                                          "Prossimi visual: {0}, fermo"};
// The labeled buttons of the TV panel, and the keys of the start hint.
inline constexpr Phrase kPrevious{"Previous", "Precedente"};
inline constexpr Phrase kNext{"Next", "Successivo"};
inline constexpr Phrase kStay{"Stay", "Resta"};
inline constexpr Phrase kMood{"Mood", "Ritmo"};
// Tooltips: a name and its key.
inline constexpr Phrase kTooltipKey{"{0} ({1})", "{0} ({1})"};
inline constexpr Phrase kKeyLeft{"Left", "Freccia sinistra"};
inline constexpr Phrase kKeyRight{"Right", "Freccia destra"};

// Sheets.
inline constexpr Phrase kWhatPlaysNext{"What plays next", "Prossimi visual"};
inline constexpr Phrase kSettings{"Settings", "Impostazioni"};
inline constexpr Phrase kNoSoundYet{"No sound yet", "Nessun suono"};
inline constexpr Phrase kListeningTo{"Listening to", "Sorgente audio"};
inline constexpr Phrase kAbout{"About", "Informazioni"};
inline constexpr Phrase kLicense{"License", "Licenza"};
inline constexpr Phrase kClose{"Close", "Chiudi"};
inline constexpr Phrase kChangeEvery{"Change visual every", "Cambia visual ogni"};
inline constexpr Phrase kChangeEveryOther{"Change visual every: {0}", "Cambia visual ogni: {0}"};

// The library.
inline constexpr CountedPhrase kChipCount{{"{1}, {0} visual", "{1}, {0} visual"},
                                          {"{1}, {0} visuals", "{1}, {0} visual"}};
inline constexpr Phrase kRestore{"Restore", "Ripristina"};
inline constexpr Phrase kRestoreAll{"Restore all", "Ripristina tutti"};
inline constexpr Phrase kFlashes{"Flashes", "Lampeggia"};
inline constexpr Phrase kNoVisuals{"No visuals available.", "Nessun visual disponibile."};
inline constexpr Phrase kNoVisualsInMood{"No visuals in this mood.",
                                         "Nessun visual con questo ritmo."};
inline constexpr Phrase kNothingLikedPointer{
    "Nothing liked yet. Click the heart while a visual plays and it shows up here.",
    "Ancora nessun Mi piace. Fai clic sul cuore mentre guardi un visual e lo ritrovi qui."};
inline constexpr Phrase kNothingLikedTouch{
    "Nothing liked yet. Double-tap a visual while it plays and it shows up here.",
    "Ancora nessun Mi piace. Tocca due volte un visual mentre lo guardi e lo ritrovi qui."};
inline constexpr Phrase kNothingHidden{
    "Nothing hidden. \"Never show this preset again\", beside the heart, moves a visual here.",
    "Nessun visual nascosto. \"Non mostrare più questo visual\", accanto al cuore, lo sposta qui."};
// What a screen reader adds to the name of a card.
inline constexpr Phrase kCardRestore{"Restore, {0}", "Ripristina, {0}"};
inline constexpr Phrase kCardPlaying{"playing", "in riproduzione"};
inline constexpr Phrase kCardLiked{"liked", "ti piace"};
inline constexpr Phrase kCardFlashes{"flashes", "lampeggia"};

// Settings.
inline constexpr Phrase kSound{"Sound", "Audio"};
inline constexpr Phrase kPlayback{"Playback", "Riproduzione"};
inline constexpr Phrase kYourVisuals{"Your visuals", "I tuoi visual"};
inline constexpr Phrase kAdvanced{"Advanced", "Avanzate"};
inline constexpr Phrase kChange{"Change", "Cambia"};
inline constexpr Phrase kAllow{"Allow", "Consenti"};
inline constexpr Phrase kAdd{"Add", "Aggiungi"};
inline constexpr Phrase kExport{"Export", "Esporta"};
inline constexpr Phrase kOpen{"Open", "Apri"};
inline constexpr Phrase kRead{"Read", "Leggi"};
inline constexpr Phrase kSwitchOn{"{0}, on", "{0}, attivato"};
inline constexpr Phrase kSwitchOff{"{0}, off", "{0}, disattivato"};
inline constexpr Phrase kBass{"Reaction to bass", "Reazione ai bassi"};
inline constexpr Phrase kBassPercent{"Reaction to bass, {0} percent",
                                     "Reazione ai bassi, {0} per cento"};
inline constexpr Phrase kPoolEvery{"{0}, every {1}", "{0}, ogni {1}"};
inline constexpr Phrase kSkipFlashing{"Skip flashing visuals", "Salta i visual con lampi"};
inline constexpr Phrase kSkipFlashingAbout{"Leaves out most fast, strobing ones",
                                           "Evita gran parte dei lampi rapidi"};
inline constexpr Phrase kKeepClean{"Keep the screen clean", "Tieni pulito lo schermo"};
inline constexpr Phrase kKeepCleanAbout{"No messages while controls are hidden",
                                        "Niente messaggi a comandi nascosti"};
inline constexpr Phrase kAddVisuals{"Add visuals", "Aggiungi visual"};
inline constexpr Phrase kAddVisualsAbout{".milk files or a .zip", "File .milk o uno .zip"};
inline constexpr Phrase kAddVisualsNoOpenGl{"Works only with OpenGL", "Funziona solo con OpenGL"};
inline constexpr Phrase kExportLiked{"Export liked", "Esporta i Mi piace"};
inline constexpr Phrase kExportLikedAbout{"One .zip", "In un solo .zip"};
inline constexpr Phrase kNothingLiked{"Nothing liked yet", "Ancora nessun Mi piace"};
inline constexpr Phrase kBuiltInNoFile{"Built-in visuals have no file",
                                       "I visual integrati non hanno un file"};
inline constexpr Phrase kHiddenVisuals{"Hidden visuals", "Visual nascosti"};
inline constexpr Phrase kNoneHidden{"None hidden", "Nessuno nascosto"};
inline constexpr CountedPhrase kHiddenCount{{"{0} hidden", "{0} nascosto"},
                                            {"{0} hidden", "{0} nascosti"}};
inline constexpr Phrase kPerformance{"Performance readout", "Dati sulle prestazioni"};
inline constexpr Phrase kPerformanceLine{"{0} fps, scale {1}, {2}", "{0} fps, scala {1}, {2}"};
inline constexpr Phrase kDecimalPoint{".", ","};
inline constexpr Phrase kVsync{"V-sync", "V-sync"};
inline constexpr Phrase kVsyncAbout{"Waits for the display, so nothing tears",
                                    "Segue lo schermo, così l'immagine non si spezza"};
inline constexpr Phrase kVsyncStuckOn{"On. The graphics driver does not turn it off",
                                      "Attivo. Il driver grafico non lo disattiva"};
inline constexpr Phrase kVsyncStuckOff{"Off. The graphics driver does not turn it on",
                                       "Disattivato. Il driver grafico non lo attiva"};
inline constexpr Phrase kFrameLimit{"Frame limit", "Limite di fotogrammi"};
inline constexpr Phrase kFrameLimitAbout{"Fewer frames mean less heat and power use",
                                         "Meno fotogrammi, meno calore e meno consumi"};
inline constexpr Phrase kFrameLimitChoice{"Frame limit, {0}", "Limite di fotogrammi, {0}"};
inline constexpr Phrase kNoLimit{"No limit", "Nessuno"};
inline constexpr Phrase kFps180{"180 fps", "180 fps"};
inline constexpr Phrase kFps120{"120 fps", "120 fps"};
inline constexpr Phrase kFps60{"60 fps", "60 fps"};
inline constexpr Phrase kFps30{"30 fps", "30 fps"};
inline constexpr Phrase kVersion{"Version {0}", "Versione {0}"};
inline constexpr Phrase kVersionUnknown{"Version unknown", "Versione sconosciuta"};

// Listening to, and the source in the performance readout.
inline constexpr Phrase kNoMicrophoneAccess{"No microphone access", "Nessun accesso al microfono"};
inline constexpr Phrase kThisDevice{"This device", "Questo dispositivo"};
inline constexpr Phrase kThisDeviceAbout{"Whatever is playing on this device",
                                         "Tutto ciò che suona su questo dispositivo"};
inline constexpr Phrase kSystemDefault{"System default", "Predefinito di sistema"};
inline constexpr Phrase kSystemDefaultAbout{"Current output device",
                                            "Dispositivo di uscita attuale"};
inline constexpr Phrase kOutputDevice{"Output device", "Dispositivo di uscita"};
inline constexpr Phrase kMicrophone{"Microphone", "Microfono"};
inline constexpr Phrase kMicrophoneAbout{"Listens through the mic", "Ascolta dal microfono"};
inline constexpr Phrase kDemoBeat{"Demo beat", "Musica di prova"};
inline constexpr Phrase kDemoBeatAbout{"Built-in 120 BPM test beat",
                                       "Base ritmica integrata a 120 BPM"};
inline constexpr Phrase kDeviceUsingDemo{"{0} (using demo beat)", "{0} (ora musica di prova)"};
inline constexpr Phrase kDeviceUsingFile{"{0} (using audio file)", "{0} (ora un file audio)"};
inline constexpr Phrase kDeviceVisualizer{"{0} (Visualizer API active)",
                                          "{0} (API Visualizer attiva)"};
inline constexpr Phrase kSourceMicrophone{"microphone", "microfono"};
inline constexpr Phrase kSourceDemo{"demo beat", "musica di prova"};
inline constexpr Phrase kSourceFile{"audio file", "file audio"};
inline constexpr Phrase kSourceSystem{"system sound", "audio di sistema"};
inline constexpr Phrase kSourceNone{"no sound", "nessun suono"};

// About.
inline constexpr Phrase kCopyright{
    "Copyright © 2026 Davide Bertoni. Free software under the GNU Affero General Public License, "
    "version 3 only (AGPL-3.0-only). It comes with no warranty.",
    "Copyright © 2026 Davide Bertoni. Software libero con licenza GNU Affero General Public "
    "License, solo versione 3 (AGPL-3.0-only). Non offre alcuna garanzia."};
inline constexpr Phrase kSourceCode{"Source code", "Codice sorgente"};
inline constexpr Phrase kPrivacyPolicy{"Privacy policy", "Informativa sulla privacy"};
inline constexpr Phrase kFlashingImages{"Flashing images", "Immagini lampeggianti"};
inline constexpr Phrase kLicenses{"Licenses", "Licenze"};
inline constexpr Phrase kLicenseMissing{"Not in this copy of the app, see the source code",
                                        "Non è in questa copia dell'app, vedi il codice sorgente"};
inline constexpr Phrase kAgpl{"GNU AGPL 3.0", "GNU AGPL 3.0"};
inline constexpr Phrase kAgplAbout{"The license of Spectrae", "La licenza di Spectrae"};
inline constexpr Phrase kLgpl{"GNU LGPL 2.1", "GNU LGPL 2.1"};
inline constexpr Phrase kLgplAbout{"The license of libprojectM", "La licenza di libprojectM"};
inline constexpr Phrase kNotices{"Notices", "Note legali"};
inline constexpr Phrase kNoticesAbout{"Libraries, fonts, and visuals by others",
                                      "Librerie, caratteri e visual di altri"};

// First run. About repeats the warning.
inline constexpr Phrase kFlashingWarning{
    "Some visuals flash quickly and may trigger seizures in people with photosensitive epilepsy.",
    "Alcuni visual lampeggiano rapidamente e possono provocare crisi epilettiche nelle persone "
    "con epilessia fotosensibile."};
inline constexpr Phrase kFirstRunTitle{"Let the visuals hear your music",
                                       "Fai sentire la tua musica ai visual"};
inline constexpr Phrase kFirstRunAbout{
    "Your device will ask for microphone access. Spectrae needs it to follow what's playing. "
    "Sound stays on this device.",
    "Il dispositivo ti chiederà l'accesso al microfono. A Spectrae serve per seguire la musica. "
    "L'audio resta su questo dispositivo."};
inline constexpr Phrase kStart{"Start", "Inizia"};
inline constexpr Phrase kAllowAndStart{"Allow and start", "Consenti e inizia"};
inline constexpr Phrase kTryDemo{"Try it with a demo beat", "Provalo con la musica di prova"};
inline constexpr Phrase kStartHintTitle{"Put some music on and sit back",
                                        "Metti un po' di musica e rilassati"};
inline constexpr Phrase kStartHintBody{
    "Visuals change on their own. OK shows the controls, Back hides them.",
    "I visual cambiano da soli. OK mostra i comandi, Indietro li nasconde."};

// No sound.
inline constexpr Phrase kNoSoundAbout{
    "Play something in any music app. The visuals join in by themselves.",
    "Avvia la musica in un'app qualsiasi. I visual la seguono da soli."};
inline constexpr Phrase kNoAccessAbout{
    "Spectrae needs microphone access to hear your music.",
    "Spectrae ha bisogno dell'accesso al microfono per sentire la tua musica."};
inline constexpr Phrase kAllowAccess{"Allow access", "Consenti l'accesso"};
inline constexpr Phrase kUseMicrophone{"Use microphone", "Usa il microfono"};
inline constexpr Phrase kGotIt{"Got it", "Ho capito"};

// Messages.
inline constexpr Phrase kUndo{"Undo", "Annulla"};
inline constexpr Phrase kLikedMessage{"Liked. It will come up more often",
                                      "Ti piace. Comparirà più spesso"};
inline constexpr Phrase kUnlikedMessage{"Removed from Liked", "Tolto dai Mi piace"};
inline constexpr Phrase kLikeFirst{"Like a few visuals first",
                                   "Prima metti Mi piace a qualche visual"};
inline constexpr Phrase kMoodEmpty{"No visuals in this mood", "Nessun visual con questo ritmo"};
inline constexpr Phrase kHintPointer{"Click for controls", "Fai clic per i comandi"};
inline constexpr Phrase kHintTouch{"Tap for controls, swipe to change",
                                   "Tocca per i comandi, scorri per cambiare"};
inline constexpr Phrase kHiddenMessage{"Hidden: {0}", "Nascosto: {0}"};
inline constexpr Phrase kRestoredMessage{"Restored: {0}", "Ripristinato: {0}"};
inline constexpr CountedPhrase kRestoredCount{{"Restored {0} visual", "Ripristinato {0} visual"},
                                              {"Restored {0} visuals", "Ripristinati {0} visual"}};
inline constexpr Phrase kNoBrowser{"Could not open a browser", "Impossibile aprire un browser"};
inline constexpr Phrase kCouldNotLoad{"Could not load {0}", "Impossibile caricare {0}"};
inline constexpr Phrase kCouldNotSaveLikes{"Could not save likes and hidden visuals",
                                           "Impossibile salvare Mi piace e visual nascosti"};
inline constexpr Phrase kNoOpenGl{"OpenGL is unavailable, so there are no visuals",
                                  "OpenGL non è disponibile, quindi non ci sono visual"};
// Above the technical reason, which stays in English.
inline constexpr Phrase kFatalError{"Spectrae has to close.", "Spectrae deve chiudersi."};

// Import and export. Each is a sentence of its own; a result can have several.
inline constexpr CountedPhrase kAdded{{"Added {0} visual", "Aggiunto {0} visual"},
                                      {"Added {0} visuals", "Aggiunti {0} visual"}};
inline constexpr CountedPhrase kDuplicates{{"{0} already in library", "{0} era già in libreria"},
                                           {"{0} already in library", "{0} erano già in libreria"}};
inline constexpr Phrase kAllDuplicates{"Already in library", "Già in libreria"};
inline constexpr CountedPhrase kUnreadable{{"{0} could not be read", "{0} non si può leggere"},
                                           {"{0} could not be read", "{0} non si possono leggere"}};
inline constexpr CountedPhrase kUnreadableFiles{
    {"Could not read {0} file", "Impossibile leggere {0} file"},
    {"Could not read {0} files", "Impossibile leggere {0} file"}};
inline constexpr Phrase kNoneFound{"No visuals found", "Nessun visual trovato"};
inline constexpr CountedPhrase kExported{{"Exported {0} visual", "Esportato {0} visual"},
                                         {"Exported {0} visuals", "Esportati {0} visual"}};
inline constexpr CountedPhrase kSkipped{{"{0} skipped", "{0} saltato"},
                                        {"{0} skipped", "{0} saltati"}};
inline constexpr Phrase kNothingToExport{"No liked visuals to export",
                                         "Nessun visual con Mi piace da esportare"};
inline constexpr Phrase kExportUnreadable{"Could not read the liked visuals",
                                          "Impossibile leggere i visual con Mi piace"};
inline constexpr Phrase kExportTooLarge{"Too many liked visuals for one .zip",
                                        "Troppi visual con Mi piace per un solo .zip"};
inline constexpr Phrase kExportFailed{"Could not export visuals", "Impossibile esportare i visual"};
// The desktop's file dialogs.
inline constexpr Phrase kVisualFiles{"Visuals (.milk, .zip)", "Visual (.milk, .zip)"};
inline constexpr Phrase kAllFiles{"All files", "Tutti i file"};
inline constexpr Phrase kZipFiles{"ZIP archive", "Archivio ZIP"};

// Only for screen readers.
inline constexpr Phrase kShowControls{"Show controls", "Mostra i comandi"};
inline constexpr Phrase kFilters{"Filters", "Filtri"};
inline constexpr Phrase kVisuals{"Visuals", "Visual"};

} // namespace spectrae::ui::words
