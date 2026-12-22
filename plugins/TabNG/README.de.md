# TabNG – modernes Nachrichtenfenster für Miranda NG

*Deutsch · [English](README.md)*

> **KI-Hinweis:** Dieses Plugin wurde KI-gestützt (Claude, Anthropic) als **Grundgerüst**
> erstellt. Jede Quelldatei trägt einen entsprechenden Kommentar. Der Code ist kein
> fertiges Produkt: Er muss von verantwortlichen Entwicklern geprüft, vervollständigt,
> mit MSVC gebaut und getestet werden (siehe „Prüfstatus“ und „Offene Punkte“).

TabNG ersetzt das klassische Nachrichtenfenster (TabSRMM, StdMsg, Scriver). Das Layout
orientiert sich an modernen Chat-Anwendungen:

```
┌──────────────────┬──────────────────────────────────────────┐
│ Chats            │ (●) Name                     🕓   ⋮      │  HeaderBar
│ [🔍 Suchen     ] ├──────────────────────────────────────────┤
│ (●) Anna   12:41 │               ┌ Heute ┐                  │
│     Bis gleich ② │  ┌─────────────────┐                     │
│ (●) Team   11:02 │  │ Hallo! 12:40    │                     │  MessageView
│     Du: ok   ×   │  └─────────────────┘   ┌──────────────┐  │
│                  │                        │ Hi 12:41 ✓✓  │  │
│  ChatListView    │                        └──────────────┘  │
│                  ├──────────────────────────────────────────┤
│                  │ [ Nachricht eingeben …            ]  (➤) │  Composer
└──────────────────┴──────────────────────────────────────────┘
```

Gezeichnet wird ausschließlich mit **Direct2D und DirectWrite** (Teil von Windows).
Es gibt **keine** Abhängigkeit zu RichEdit (für den Verlauf), IEView, Internet Explorer,
WebView2, Chromium oder einer anderen Browser-Engine. Avatare werden über WIC
(ebenfalls Windows-Bestandteil) in Direct2D-Bitmaps umgewandelt.

## Einbau in den Miranda-NG-Quellbaum

1. Patch im Wurzelverzeichnis einspielen (`git apply TabNG-komplett.patch`). Er legt
   `plugins/TabNG` an und trägt das Projekt in `bin15`–`bin18/mir_full.sln` ein.
   Die Warnungen „trailing whitespace“ betreffen nur die CRLF-Zeilenenden der
   Sprachpakete und sind harmlos.
2. Projektmappe öffnen (z. B. `bin15/mir_full.sln`), das Projekt liegt im selben Ordner
   wie TabSRMM und Scriver.
3. Release x64 bauen → `Plugins\TabNG.dll`.
4. In Miranda NG **TabSRMM, StdMsg und Scriver deaktivieren** – TabNG meldet
   `MIID_SRMM` und schließt sich mit den anderen Nachrichtenmodulen aus.
5. Sprachpakete: `langpacks/english/Plugins/TabNG.txt` (englische Vorlage) und
   `langpacks/german/Plugins/TabNG.txt` (deutsch) – im Format von `lpgen`.

Voraussetzung: Windows 7 SP1 mit Plattform-Update oder neuer. Farbige Emoji und dunkle
Titelleiste ab Windows 10, abgerundete Fensterecken ab Windows 11.

## Was umgesetzt ist

| Bereich | Umsetzung |
|---|---|
| Fenster | Ein Hauptfenster für alle Chats, Größe/Position und Breite der Chatliste werden gespeichert, Trennlinie mit der Maus verschiebbar, DPI-bewusst (Per-Monitor) |
| Chatliste links | Avatar (Bild oder Initialen auf Farbkreis), Name, Zeit, Vorschau der letzten Nachricht, „schreibt …“, Zähler ungelesener Nachrichten, × zum Schließen beim Überfahren, Mittelklick schließt, Rechtsklick = Kontaktmenü + „Chat schließen“, Suchfeld filtert nach Namen |
| Kopfzeile | Avatar, Name, Status bzw. „schreibt …“; Knöpfe „Verlauf“ (öffnet das Verlaufsmodul) und „⋮“ (Kontaktmenü); Klick auf den Namen öffnet die Kontaktinformationen |
| Verlauf | Sprechblasen mit Zipfel, Gruppierung, Datumstrenner (Heute/Gestern/Wochentag/Datum), Zeitstempel in der Blase, Haken für ausstehend 🕓 / gesendet ✓ / zugestellt ✓✓ / gelesen ✓✓ (blau) / Fehler, anklickbare Links, farbige Emoji, Hintergrundmuster, Overlay-Scrollbalken, weiches Scrollen, Knopf „nach unten“ mit Zähler neuer Nachrichten, ältere Nachrichten werden beim Hochscrollen nachgeladen, nur der sichtbare Bereich wird gezeichnet |
| Textauswahl | Text mit der Maus in einer oder über mehrere Blasen markieren (auch Bildunterschriften), Doppelklick markiert ein Wort, Umschalt+Klick erweitert, Strg+C kopiert, Strg+A markiert alle geladenen Nachrichten; Ziehen über/unter den Verlauf scrollt |
| Zitate / Antworten | Antworten zeigen die zitierte Nachricht über dem Text (Absender + bis zu drei Zeilen). Erkannt werden Threemas Zeile `> quote #<id>` und `DBEVENTINFO::szReplyId`; die ID wird mit `db_event_getById` gesucht (wie gespeichert, in Großbuchstaben oder als Dezimalzahl in beiden Bytereihenfolgen). Ein Klick auf das Zitat springt zur ursprünglichen Nachricht (älterer Verlauf wird bei Bedarf nachgeladen) |
| Kontextmenü | Kopieren (die Markierung, falls vorhanden), Link kopieren, Zitieren (über `Srmm_Quote`), Erneut senden bei Fehlern |
| Eingabe | Abgerundetes Feld, wächst bis 6 Zeilen, Platzhaltertext, Smiley-Knopf, Sende-Knopf, Entwurf je Chat (auch über Neustarts in der DB), Tipp-Benachrichtigung an das Protokoll |
| Smileys | Text-Smileys wie `:)`, `:-D`, `;)`, `<3` werden beim Tippen durch Emoji ersetzt; der Smiley-Knopf öffnet eine Emoji-Auswahl (siehe unten) |
| Senden | Wie TabSRMM: `PSS_MESSAGE` → `ME_PROTO_ACK` → `ME_MSG_PRECREATEEVENT` → `db_event_replace`; 60 s Zeitüberschreitung |
| Dateien senden | Eine oder mehrere Dateien (keine Ordner) auf Kopfzeile, Verlauf oder Eingabe des aktiven Chats ziehen öffnet den üblichen Datei-Sendedialog, sofern Protokoll und Online-Status dies erlauben |
| Ereignisse | `ME_DB_EVENT_ADDED/EDITED/DELETED/DELIVERED`, `ME_PROTO_CONTACTISTYPING`, `ME_PROTO_ACK`, `RemoteRead`-Einstellung (Lesebestätigung), Statuswechsel, Avatarwechsel – alle per `PostMessage` in den UI-Thread |
| Ohne offenes Fenster | Ton + blinkendes Symbol in der Kontaktliste (`Srmm_AddEvent`), Öffnen über `MS_MSG_READMESSAGE`; optional automatisches Öffnen |
| Ausgeblendete Gruppen | Eingehende Ereignisse öffnen ausgeblendete Gruppenkontakte nicht automatisch. Bereits offene Sitzungen werden weiter aktualisiert; bei einer Hervorhebung kann der Kern die Gruppe wieder einblenden. |
| Metakontakte | Ereignisse von Unterkontakten werden dem Metakontakt zugeordnet |
| Farbschema | Hell / Dunkel / wie Windows (wechselt live mit der Systemeinstellung) |
| Optionen | *Optionen → Nachrichtensitzungen → TabNG*: Farbschema, Schriftgröße, Sekunden, Eingabetaste sendet, automatisch öffnen, Text-Smileys ersetzen, Anzahl geladener Nachrichten |

### Tastenkürzel

| Taste | Aktion |
|---|---|
| Eingabe | Senden (Umschalt+Eingabe = neue Zeile; umschaltbar auf Strg+Eingabe) |
| Strg+Tab / Strg+Umschalt+Tab | nächster / vorheriger Chat |
| Strg+W | Chat schließen |
| Bild↑ / Bild↓ | Verlauf blättern (auch während der Eingabe) |
| Strg+A | alles markieren (Eingabe) bzw. alle geladenen Nachrichten, wenn der Verlauf den Fokus hat |
| Strg+C | markierten Text des Verlaufs kopieren (auch aus der Eingabe heraus, wenn dort nichts markiert ist) |
| Esc (Verlauf) | Markierung aufheben, zurück zur Eingabe |

## Was aus TabSRMM übernommen wurde

Nicht der Code des Verlaufs/Containers, sondern die **Schnittstellen und Abläufe**:
Dienstnamen (`MS_MSG_SENDMESSAGE(W)`, `MS_MSG_READMESSAGE`, `MS_MSG_TYPINGMESSAGE`),
der Sendeablauf aus `sendqueue.cpp` (ACK, `hevPreCreate`, `db_event_replace`), die
Behandlung neuer Ereignisse aus `mim.cpp` (`MessageEventAdded`) und der Kontaktmenüeintrag
„&Nachricht“. TabNG verwendet bewusst **nicht** `CSrmmBaseDialog`, weil diese Basisklasse
RichEdit-Steuerelemente für Verlauf und Eingabe voraussetzt.

## Aufbau

| Datei | Inhalt |
|---|---|
| `src/main.cpp` | Plugin-Einstieg, Dienste, Hooks, Dispatcher-Fenster (Thread-Wechsel) |
| `src/errors.*` | Fehlermeldungen, SEH-Schutz aller Einstiegspunkte |
| `src/filesec.*` | Sicherheitsprüfung von Dateien, Virenscan, sicheres Öffnen |
| `src/media.*` | Hintergrundprüfung, Bildvorschau, Audiodauer, Audioplayer |
| `src/viewer.cpp` | Bildbetrachter |
| `src/emoji.*`, `src/emoji_data.h` | Ersetzen von Text-Smileys, Emoji-Auswahl, Emoji-Tabellen (generiert) |
| `src/chat.cpp` | Pflichtanbindung an die Gruppenchat-API des Kerns |
| `src/mainwnd.*` | Hauptfenster, Layout, Sitzungsverwaltung, Ereignisverteilung |
| `src/session.*` | Chat-Sitzung: Laden aus der DB, Senden/ACK, Zustellstatus, Entwurf, Tippen |
| `src/d2d.*` | Direct2D/DirectWrite/WIC-Fabriken, Basisklasse `D2DWindow`, Avatar-Cache |
| `src/chatlist.cpp` | linke Chatliste |
| `src/header.cpp` | Kopfzeile |
| `src/messageview.cpp` | Verlauf mit Sprechblasen |
| `src/composer.cpp` | Eingabebereich |
| `src/theme.*` | Farbschemata hell/dunkel, dunkle Titelleiste |
| `src/options.cpp` | Optionsseite |
| `src/utils.cpp` | Zeit-/Datumsformatierung, Initialen, Zwischenablage |

## Zustell- und Lesebestätigungen

Eigene Nachrichten zeigen ihren Zustand unten rechts in der Sprechblase:

| Symbol | Bedeutung | Quelle |
|---|---|---|
| 🕓 | an das Protokoll übergeben, noch keine Antwort | `PSS_MESSAGE` |
| ✓ grau | gesendet – der Server hat die Nachricht angenommen | `ME_PROTO_ACK` (Erfolg), Ereignis in der Datenbank |
| ✓✓ grau | auf dem Gerät des Empfängers zugestellt | `db_event_delivered()` → `ME_DB_EVENT_DELIVERED` |
| ✓✓ blau | vom Empfänger gelesen | Kontakteinstellung `RemoteRead` (DWORD, Protokollmodul) = letztes gelesenes eigenes Ereignis |

Der Core löst bei `ME_DB_EVENT_DELIVERED` nur ein Ereignis aus und speichert nichts. TabNG
schreibt deshalb das JSON-Feld `"dlv": 1` in das eigene Ereignis (`db_event_setJson`), damit
die zwei Häkchen einen Neustart überstehen. `RemoteRead` wirkt kumulativ: alle eigenen
Nachrichten bis zu diesem Ereignis (oder, wenn es nicht geladen ist, bis zu seiner Zeit)
gelten als gelesen.

Ein Protokoll muss bei einer Zustellbestätigung nur `db_event_delivered()` aufrufen und bei
einer Lesebestätigung `RemoteRead` setzen. WhatsApp und Threema brauchen dafür kleine Patches
(eigene Commits). In Gruppenchats zählt die erste Bestätigung eines beliebigen Mitglieds.

## Smileys und Emoji

* **Text-Smileys** werden durch Unicode-Emoji ersetzt, sobald das Wort zu Ende ist, also
  wenn ein Leerzeichen, Zeilenumbruch oder Satzzeichen folgt, und beim Senden: `:)` `:-)` → 🙂,
  `:(` → 🙁, `:D` → 😃, `;)` → 😉, `:P` → 😛, `:O` → 😮, `:*` → 😘, `:'(` → 😢, `:|` → 😐,
  `:/` → 😕, `>:(` → 😠, `O:)` → 😇, `B-)` → 😎, `^^` → 😊, `xD` → 😆, `<3` → ❤️, `</3` → 💔,
  `(y)` → 👍 und einige mehr (Tabelle in `src/emoji_data.h`). Ersetzt werden nur ganze
  Wörter, URLs oder `:Daniel` bleiben also unverändert; eingefügter Text aus der
  Zwischenablage wird nicht verändert. Die Ersetzung lässt sich in den Optionen abschalten.
* Der **Smiley-Knopf** links neben dem Eingabefeld öffnet darüber eine Emoji-Auswahl:
  Reiter für zuletzt verwendet, Smileys, Personen, Natur, Essen & Trinken, Aktivitäten,
  Gegenstände und Symbole, Blättern mit dem Mausrad. Ein Klick fügt das Emoji an der
  Cursorposition ein; die Auswahl bleibt für weitere Emoji offen und schließt mit Esc,
  einem Klick daneben oder dem Knopf.
* Emoji werden als normale Unicode-Zeichen gesendet, jedes Protokoll und jeder Client kann
  sie also anzeigen. Der Verlauf zeigt sie farbig (Segoe UI Emoji). Im Eingabefeld werden
  die Emoji farbig über das EDIT-Steuerelement gezeichnet (Direct2D-DC-Render-Target, ab
  Windows 8.1). Die Emoji-Tabellen sind
  mit Escapes (`\U0001F642`) generiert, weil die Projekte ohne `/utf-8` übersetzt werden.

## Dateien, Bilder und Audio

Dateiereignisse (`EVENTTYPE_FILE`) erscheinen als eigene Blasen:

* **Bilder** (PNG, JPEG, GIF – erstes Bild, BMP, WebP): Vorschau in der Blase (max. 330 DIP,
  EXIF-Drehung wird berücksichtigt), Uhrzeit und Haken liegen auf dem Bild. Ein Klick
  öffnet den **Bildbetrachter** über dem Hauptfenster (Esc/Klick daneben schließt,
  Rechtsklick: mit Standardprogramm öffnen, im Ordner anzeigen).
* **Audio** (MP3, OGG/Opus, M4A, WAV, FLAC): Play/Pause-Knopf, Fortschrittsbalken (Klick
  springt), Dauer. Wiedergabe über Media Foundation (Media Engine, nur Audio).
* **Andere Dateien**: Karte mit Symbol (Farbe nach Risiko), Name, Größe und Status.
* **Cloud-Dateien** werden **nie automatisch** heruntergeladen – erst nach Klick
  (`Srmm_DownloadOfflineFile` mit `OFD_DOWNLOAD`, nie `OFD_RUN`). Fortschritt als Ring.
* Kontextmenü: Herunterladen, Öffnen, mit Standardprogramm öffnen, im Ordner anzeigen,
  Speichern unter, Dateinamen kopieren; bei Warnungen steht der Grund oben im Menü.

### Sicherheitsprüfungen (`src/filesec.cpp`, `src/media.cpp`)

| Stufe | Prüfung |
|---|---|
| Name | Versteckte Richtungszeichen (RTLO-Trick), unsichtbare Zeichen, doppelte Endungen (`rechnung.pdf.exe`), viele Leerzeichen vor der Endung, Punkte/Leerzeichen am Ende, Pfadanteile. Gefährliche Typen nach eigener Liste **und** `AssocIsDangerous()` von Windows (Programme, Skripte, Verknüpfungen, ISO/VHD, Makro-Office, CHM …). Anzeige nur mit bereinigtem Namen. |
| Inhalt | Die ersten Bytes werden geprüft: Windows-Programm (`MZ`), Verknüpfung, Skript/HTA ⇒ **gefährlich, egal wie die Datei heißt**. Vorschau nur, wenn Endung **und** Inhalt ein unterstütztes Bild-/Audioformat sind. |
| Virenscan | Jede eingehende Datei geht durch `IAttachmentExecute::Save()`: Windows ruft den installierten Virenscanner (z. B. Defender) auf und setzt das *Mark of the Web* (Internet-Zone, ohne Kontakt- oder Serverdaten). Blockierte/entfernte Dateien werden als „Blockiert“ angezeigt. Kann nicht gescannt werden, gibt es keine Vorschau. |
| Öffnen | Gefährliche oder blockierte Dateien öffnet TabNG **nie**. Alles andere über `IAttachmentExecute::CheckPolicy/Prompt/Execute` – Windows-Richtlinien und -Warnung greifen; bei Dokumenten/Archiven/unbekannten Typen fragt Windows immer nach. |
| Vorschau | Hintergrund-Thread mit SEH-Schutz; Datei wird einmal in den Speicher gelesen (max. 30 MB) und genau diese Bytes werden geprüft und dekodiert; max. 50 Megapixel bzw. 20 000 px Kantenlänge; nur Decoder von Microsoft (WIC-Hersteller-Prüfung), keine Fremd-Codecs; Container-Format muss zum erkannten Format passen. |
| Audio | Nur nach Virenscan und nur für erkannte Formate, max. 100 MB. |
| Sonstiges | Keine Netzwerkpfade (UNC), keine Symlinks/Reparse-Points, keine Ordner. Der Worker-Thread hält eine Referenz auf die DLL, damit ein langsamer Scan beim Beenden keinen Absturz verursacht. |

**Grenzen – bitte bewusst entscheiden:**

* Der Schutz vor Schadsoftware hängt am installierten Virenscanner. Ohne registrierten
  Scanner setzt Windows nur das Mark of the Web.
* Bild- und Audiodekoder laufen im Miranda-Prozess. Media Foundation kann für Audio
  auch Codecs von Drittanbietern laden. Stärkste weitere Stufe wäre ein eigener,
  eingeschränkter Hilfsprozess (AppContainer/Low Integrity) für das Dekodieren.
* „Speichern unter“ übernimmt der Kern; die Prüfung von TabNG greift dort erst, wenn die
  Datei über TabNG geöffnet wird.
* Animierte GIFs zeigen nur das erste Bild; Videos, HEIC und SVG bekommen keine Vorschau
  (SVG kann Skripte enthalten).

## Fehlerbehandlung

Alle Einstiegspunkte von TabNG – Fensterprozeduren, Hooks, Dienste, das Unterklassen-
Fenster der Eingabe – laufen durch einen SEH-Schutz (`src/errors.cpp`). Eine
Zugriffsverletzung o. Ä. beendet Miranda nicht mehr, sondern:

* erzeugt eine Fehlermeldung mit Ort, Ausnahmecode und `Modul+Offset` (als Popup, falls
  ein Popup-Plugin installiert ist, sonst als Meldungsfenster; jede Meldung nur einmal,
  höchstens fünf Meldungsfenster pro Sitzung) und schreibt sie ins TabNG-Protokoll,
* schaltet den betroffenen Bereich in einen Fehlerzustand mit Hinweistext; ein Klick
  versucht es erneut.

Daneben melden fehlgeschlagene Direct2D-/DirectWrite-Aufrufe ihren HRESULT, und
Sendefehler (Protokoll kann nicht senden, Server lehnt ab, Zeitüberschreitung) stehen
im Kontextmenü der Nachricht und werden als Hinweis angezeigt. Fehlt Direct2D, bleibt
das Plugin geladen (der Kern hält einen Zeiger auf dessen Chat-Einstellungen) und
meldet beim Öffnen eines Chats einen Fehler.

Einschränkungen: Das Projekt wird ohne C++-Ausnahmebehandlung gebaut (`/EH` aus). Nach
einer abgefangenen Ausnahme laufen die Destruktoren der abgebrochenen Funktionen nicht,
es können also Ressourcen verloren gehen. Deshalb fordert die Meldung zum Neustart auf.
Stapelüberläufe und Haltepunkte werden bewusst nicht abgefangen.

## Prüfstatus

* Alle Quelldateien wurden mit MinGW-w64 (GCC 13, `-std=c++17`, `-D_WINDOWS`, ohne
  `-fpermissive`) gegen die aktuellen Miranda-NG-Header **syntaktisch geprüft – fehlerfrei**.
  Der SEH-Schutz (`__try/__except`) ist nur unter MSVC aktiv und wurde daher nicht mitgeprüft.
  Dafür waren an einer Kopie der Header Anpassungen nötig (`typename` in `m_gui.h`,
  eine Vorwärtsdeklaration in `m_string.h`, eine MSVC-spezifische Vorlage in
  `m_protoint.h`); am Plugin selbst nicht.
* Für `mfmediaengine.h` (fehlt in MinGW) wurde zur Prüfung eine Ersatzdeklaration
  verwendet; der Media-Engine-Code ist daher nur gegen diese Deklaration geprüft.
* Alle Texte im Quelltext (Kommentare, Oberfläche, Meldungen) sind englisch; die deutsche
  Oberfläche kommt über das Sprachpaket. Die README gibt es auf Englisch (`README.md`) und
  Deutsch (`README.de.md`).
* **Nicht** mit MSVC gebaut, **nicht** gelinkt, **nicht** zur Laufzeit getestet.

## Offene Punkte (für die weitere Entwicklung)

1. **Gruppenchats**: Räume werden wie Kontakte geöffnet (`ShowRoom` -> `MS_MSG_SENDMESSAGEW`),
   der Verlauf wird aus der Datenbank gelesen; gesendet wird über `Chat_SendUserMessage`,
   die Nachricht erscheint, sobald das Protokoll sie speichert. Noch nicht umgesetzt:
   Teilnehmerliste, Thema-/Statusereignisse des Raums, Absendername über Dateinachrichten.
2. **Eingabefeld**: Derzeit ein Standard-EDIT-Steuerelement (kein RichEdit) unter einer
   Direct2D-Oberfläche; farbige Emoji werden darübergezeichnet. Ein vollständig selbstgezeichnetes Feld braucht TSF (Text Services
   Framework) für IME, Undo, Barrierefreiheit – größerer Aufwand, als eigene Stufe planen.
3. **Textauswahl im Verlauf**: nur mit der Maus (keine Tastaturauswahl), Zitatboxen und
   Absendernamen gehören nicht zur Auswahl. **Antworten** werden nur angezeigt; eine Antwort
   im Threema-Format zu senden ist noch nicht umgesetzt.
4. **Protokolle ohne ACK** (`SMODE_NOACK` in TabSRMM, Rückgabe 0 von `PSS_MESSAGE`):
   Verhalten klären, aktuell greift die Zeitüberschreitung.
5. **SmileyAdd-Pakete** (eigene Smiley-Bilder), Emoji-Suche und Hautfarben, **Büroklammer-Knopf** für Dateien,
   **Antworten/Reaktionen** (`szReplyId`, `ME_DB_EVENT_REACTION`), **Bearbeiten/Löschen**
   eigener Nachrichten, animierte GIFs, Video-Vorschau, Hilfsprozess für das Dekodieren.
6. **SRMM-Knopfleiste** (`Srmm_GetNthButton`) und **Statussymbole** anderer Plugins,
   **`ME_MSG_WINDOWEVENT`** für Plugins wie Typing Notify, Popups, Send-Later,
   Mehrfachversand.
7. **Barrierefreiheit**: UI-Automation-Provider für die selbstgezeichneten Bereiche.
8. **Leistung** bei sehr langen Verläufen: Textlayouts werden je Nachricht gecacht; bei
   zehntausenden geladenen Nachrichten ggf. Layouts außerhalb des Sichtbereichs freigeben.
9. Sitzungen sind an das Fenster gebunden – nach dem Schließen ist die Chatliste leer
   (Entwürfe bleiben erhalten). Optional: offene Chats beim Start wiederherstellen.
