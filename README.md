# GIF-Keychain (Waveshare ESP32-S3-LCD-1.69)

Schlüsselanhänger, der GIFs abspielt. GIFs werden per WLAN vom Handy hochgeladen;
die Upload-Seite rechnet **jedes** GIF (oder JPG/PNG) im Browser auf 240×280 um.

## Flashen

1. VS Code + Erweiterung **PlatformIO IDE** installieren.
2. Diesen Ordner in VS Code öffnen (`File → Open Folder`). PlatformIO lädt beim
   ersten Mal Plattform und Libraries (dauert ein paar Minuten).
3. Board per USB-C anschließen (Datenkabel!).
4. Unten in der Statusleiste auf **→ (Upload)** klicken.
   - Wird das Board nicht erkannt: **BOOT gedrückt halten**, kurz **RST** drücken,
     BOOT loslassen, nochmal Upload.
5. Beim allerersten Start wird der Flash formatiert („Starte…“ bleibt ein paar Sekunden).

## Bedienung

| BOOT-Knopf | Aktion |
|---|---|
| kurz | nächstes GIF (im Upload-Modus: Info-Screen ein/aus) |
| lang (1,2 s) | Upload-Modus (WLAN) an/aus |

**Upload:** Upload-Modus starten → Handy mit WLAN **GIF-Keychain**
(Passwort **gifgifgif**) verbinden → Seite öffnet sich automatisch, sonst
`http://192.168.4.1` aufrufen → GIF auswählen.

- „Füllen“ schneidet das GIF auf das Display zu, „Ganz zeigen“ lässt schwarze Ränder.
- Sehr lange GIFs werden auf max. 300 Frames ausgedünnt, max. 4 MB pro GIF.
- Das WLAN geht nach 10 Minuten ohne Nutzung von selbst aus (spart Akku).
- Das zuletzt gezeigte GIF wird gemerkt.

WLAN-Name, Passwort und Helligkeit stehen oben in `src/main.cpp`.

## Heim-WLAN-Modus

Auf der Upload-Seite unter **WLAN** dein Heim-WLAN eintragen („Suchen“ zeigt die
Netze in der Nähe) → **Speichern & verbinden**. Ab dann verbindet sich der
Anhänger beim Upload-Modus (BOOT lang) automatisch mit deinem WLAN:

- Seite: **http://keychain.local**, oder die IP-Adresse, die auf dem Display steht
  (manche Android-Handys können `.local` nicht, dann die IP nehmen).
- Wird das Heim-WLAN nicht gefunden (unterwegs, Passwort falsch), macht der
  Anhänger nach ca. 12 s wie bisher sein eigenes WLAN **GIF-Keychain** auf.
- „Gespeichertes WLAN vergessen“ löscht die Daten wieder.

## GIF-Suche (GIPHY)

Geht nur im Heim-WLAN-Modus, weil das Handy dafür Internet braucht.
Einmalig einen kostenlosen API-Key holen: auf
[developers.giphy.com](https://developers.giphy.com/dashboard/) anmelden →
„Create an API Key“ → **API** wählen → Key auf der Upload-Seite unter
„GIF suchen“ einfügen. Der Key wird auf dem Anhänger gespeichert.
Dann: Suchbegriff eingeben, GIF antippen, es wird wie ein eigenes GIF
umgerechnet und hochgeladen.

## Akku

`SYS_EN` (GPIO 41) wird beim Start auf HIGH gesetzt, damit das Board am Akku
eingeschaltet bleibt. Das gilt für die aktuelle Board-Version (V2). Falls du
eine alte V1 hast, ist es GPIO 35. Einschalten am Akku: **PWR**-Knopf drücken.

## Wenn etwas nicht passt

- **Bild verschoben / Streifen am Rand:** Offsets in `Arduino_ST7789(...)` (`0, 20, 0, 20`) anpassen.
- **Farben invertiert:** `true /*IPS*/` auf `false` setzen.
- **Bildfehler / Flackern:** in `setup()` `gfx->begin(80000000)` auf `40000000` senken.
- Serielle Ausgabe: PlatformIO → Monitor (115200 Baud).

## Upload-Seite ändern

Die Seite liegt in `web/`. Nach Änderungen `python web/build_page.py` ausführen,
das erzeugt `src/web_page.h` neu.
