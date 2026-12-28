# RID Broadcast controls

RID Broadcast uses the current GPS fix as the map origin. A fix is required
for manual or automatic dot placement. The displayed map span changes with zoom.

## Mini v3 and Marauder v7

- Move the stick left/right (or up/down) to select a toolbar action, then click
  the center to use it.
- Select **Place dot** to enter map mode. Move the stick to position the yellow
  cursor, then click the center to place a dot.
- Hold the center for at least 0.7 seconds to return to the toolbar. This hold
  does not place a dot.
- Cursor position is preserved when switching between the map and toolbar.

## Cardputer ADV and Core2 with M5 Faces keyboard

- Use **WASD** to navigate. The Cardputer's printed arrow keys (`; . , /`) also
  work.
- Press **Enter** to use the selected toolbar action or place a dot at the cursor.
- **Tab**, **Backspace**, or the backtick key returns from the map to the toolbar.
- Select **Exit** in the toolbar to leave RID Broadcast.

The toolbar includes Place dot, Zoom out, Zoom in, Add 1 dot, Add 5 dots,
Delete last, Pause/Resume TX, and Exit. Placement clicks are processed on release
so a held center button can return to tools without adding an unwanted dot.

## Touch displays

Tap the map to place a dot. Use the visible zoom, add, delete, transmission, and
exit buttons. Button presses and releases are owned by this screen so they do
not activate menu controls underneath it.
