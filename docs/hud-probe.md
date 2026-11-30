# HUD probe

Moving the game's HUD at draw level (the way the MHGU port does it) needs to know which draws are which part: the health
bar, the item bar, the minimap. The probe finds that out.

1. **Number the draws.** Every frame's draws are numbered 0, 1, 2… in the order the game issues them. A trace (the capture
   button, or `<data>/trazar`) prints each draw's number: `F draw #137 prim 4 n 6 …`, with its render target, viewport,
   scissor, vertex values, and the shaders and textures it binds. The HUD is the run of draws near the end of the frame
   that render to the full screen with blending.
2. **Hide a run.** Settings → Debug → HUD probe: *Skip the last draws* and *Hide how many* (counted back from the end of
   the frame, where the HUD is drawn), or `hud_probe_tail = 0,20` in `mhr.ini`. By absolute number: `hud_probe_hide = 140-149`. It applies within a second. The listed draws are not drawn, so whatever disappears from the screen is what
   those draws were.
3. **Narrow down.** Start with a wide run over the HUD's draws, then halve it until one element goes. Write down the
   numbers (and what vanished), in the same scene: numbers shift between scenes, but stay the same while the scene's HUD
   does.
4. **Send** `log.txt` with the trace in it and the list of what you found.

What the traces showed: the HUD's vertices are local to each element, and the element's place is the world matrix in the
vertex shader's first constant buffer (floats 32..47, the place at 44..45, in a 1920x1080 canvas). `hud_parts.h` groups
the elements into pieces by draw order (the game draws each GUI element in one run) and moves the matrix for the draw.
