# Reporting a problem

Open an issue on this repository's issue tracker using the bug report
template. The most useful thing you can attach is the launcher's support
report.

## Make a support report

1. Open **Project 8 Native** (on a Steam Deck, the same entry you play from).
2. Go to **Help > Create a support report**. After a failed launch, the Play
   screen also offers **Review support report**, which opens the same preview.
3. Read the preview. It shows exactly what will be written.
4. Choose **Save report**. It is written as `support/report.json` in the
   launcher's logs folder. **Help > Where are my files?** shows that folder.

Saving only creates a local file. Nothing is uploaded or sent anywhere.

**Included:** build identifiers, whether your game data passed the disc check,
the graphics backend and numeric GPU identifiers, the result of the last
launch, and the settings you chose and the ones in effect.

**Not included:** file paths, your saves, game files, launch arguments,
environment variables, memory addresses, logs or screenshots.

## What to put in the issue

- `report.json` from above.
- Your device: Steam Deck LCD or OLED; or your operating system and version
  (Linux distribution, Windows or macOS), GPU **by name** (the report only has
  numeric IDs) and driver version; on a Mac, the model and chip. On Windows,
  use the Windows report template.
- The version of Project8Native (shown in **Help > About**).
- What you did, what you expected, what happened, and whether it happens
  again. For a drop in smoothness, say which level and which area.
- If it is visual, a photo or short phone video. The report contains no
  screenshots.
- If the launcher or game showed a reason for refusing to start, the exact
  sentence.

**Do not attach game files, your disc image, or anything copied or prepared
from it.** Do not share saves publicly unless you want to.

## Before you report

Check [KNOWN_ISSUES.md](KNOWN_ISSUES.md). If your problem is listed there, a
report is still welcome when you have something new to add, such as a way to
make it happen every time.
