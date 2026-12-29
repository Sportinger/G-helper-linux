# Claude Instructions

## App starten

```bash
pkill -x g-helper-linux 2>/dev/null; sleep 0.5; setsid "$(git rev-parse --show-toplevel)"/build/g-helper-linux >/dev/null 2>&1 &
sleep 2
pgrep -x g-helper-linux && echo "App läuft"
```

Immer erst die alte Instanz beenden: Es läuft nur eine pro Sitzung, ein zweiter Start holt nur deren Fenster nach vorn.
`-x` (exakter Prozessname) statt `-f`, sonst trifft pkill auch die eigene Shell, deren Kommandozeile den Projektpfad enthält.
Kein XEmbed-Tray-Symbol verwenden: Es hat gnome-shell und damit die ganze Sitzung abstürzen lassen (29.12.2026).
Änderungen am Tray zuerst mit `tests/gnome_sandbox.sh` prüfen, nie direkt in der laufenden Sitzung.

## Bauen und testen

```bash
cmake -S . -B build -G Ninja && cmake --build build && ctest --test-dir build -j6 --output-on-failure
```

Die Tests laufen auf einem privaten D-Bus gegen `tests/mock_asusd.py` und ändern nichts am Laptop.
Benötigt asusd (asusctl ≥ 6.4) auf dem System; Quellcode liegt in `~/src/asusctl`.

## Modi und Presets

`ModeController` verwaltet Lüfter-Presets, Power-Presets und Modi (= Zuordnung je eines Lüfter- und Power-Presets).
Umgeschaltet wird nur im Hauptfenster und Tray. Das Edit-Fenster stellt nur ein: Auswählen dort aktiviert nichts. asusd kennt nur eine Kurve pro
Profil, deshalb liegen die Presets in den App-Einstellungen; das gewählte wird in den Platz des aktiven Profils geschrieben.
Die Plätze der anderen Profile müssen immer das Preset ihres eigenen Modus enthalten, sonst schaltet Fn+F5 falsch.

## Screenshot (ohne Display)

```bash
GHELPER_SCREENSHOT=/pfad/shot.png QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software ./build/g-helper-linux
```

Rendert das Hauptfenster nach 3 s in eine PNG-Datei und beendet sich.
Mit `GHELPER_OPEN=<objectName>` (z. B. `dgpuAppsDialog`, `settingsPopup`) wird vorher ein Dialog geöffnet, mit
`tuning0` bis `tuning2` das Edit-Fenster (Modes/Fans/Power).
Dafür `XDG_CONFIG_HOME` auf einen leeren Ordner setzen, sonst wird der Autostart auf diesen Build umgeschrieben.

## Git Workflow

Nach jeder Änderung am Code immer committen und pushen:

```bash
git add <geänderte-dateien>
git commit -m "Beschreibung der Änderung"
git push
```
