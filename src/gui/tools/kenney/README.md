# Kenney Input Prompts 1.5 (CC0)

Source: https://kenney.nl/assets/input-prompts (Creative Commons Zero; `assets/ui/fonts/kenney/License.txt`). Brought over from
Ruby: Tunnel Vision's copy (`RubyTunnelVision-source-sdk-2013/tools/hud/font_sources/kenney/`, the pack's per-device fonts renamed
`<set>.ttf`). The launcher ships `xbox.ttf` ("Kenney Input Xbox Series"), `ps.ttf` ("Kenney Input PlayStation Series") and
`switch.ttf` ("Kenney Input Nintendo Switch") in `assets/ui/fonts/kenney/`; these `<set>.map.txt` files name each glyph's
private-use codepoint, and `src/launcher_prompts.cpp` (PromptGlyphIcon) carries the ones the prompt chips use.
