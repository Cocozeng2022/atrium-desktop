# Atrium Controls

Version 1.1 · December 2026 · [简体中文](CONTROLS.md)

Every control in Atrium has one definition. This document specifies their structure, dimensions and states; the native shell and Settings each have an implementation, and both follow this document. Values come from the [Design Guidelines](DESIGN_EN.md) (grid, type scale, ink, shape, icons, states).

Surfaces only compose controls and never draw controls themselves; when a needed control is not here, add it to the control library first.

---

## Foundations

### States

All controls use the same set of states (Design Guidelines §9), expressed as 0–1 progress advancing at the prescribed rates:

| State | Progress | Appearance |
| --- | --- | --- |
| Hover | Approach 20/s in, 11/s out | Plate fades from transparent to Hover |
| Press | Approach 30/s | Plate shifts from Hover to Press; standalone graphics scale down: icon button icons and tiles to 0.92, cards (notifications, Stage Manager, widgets) to 0.97 |
| Selected | Immediate | Accent fill, white content; on hover, Hover overlays the accent |
| Disabled | Immediate | Faint content, no plate, ignores pointer input; coloured content (app icons, images) at 50% opacity |
| Keyboard focus | Immediate | 1-wide accent outline along the contour, with a 1-wide inner backing stroke |

**Plate.** A plate's colour is determined solely by state:

> plate = mix(Hover × hover, Press, press)

Hover progress sets the strength of Hover, and press progress pulls it towards Press. Controls do not tune opacity separately.

**Click ripple.** Clicking tiles and cards inside panels spreads a ripple from the pointer: white 22% with light ink, white 60% with dark ink, using the duration in Design Guidelines §8 and decaying as (1 − t)².

**Corners.** Controls themselves are capsules or circles; rows and plates embedded inside a container take concentric radii (Design Guidelines §6) passed in by the container.

**Hit targets.** At least 32 × 32; controls drawn smaller than this (page dots, 24 icon buttons) expand outwards to 32.

### Surfaces

A control keeps the same shape, dimensions and states across glass and solid surfaces, with only two differences:

- Ink on glass switches automatically with the backdrop and carries a halo; solid surfaces have no halo.
- The filled part of a slider uses Text on glass and Accent on solid surfaces.

---

## Controls

### Button

Capsule, Body text, with an optional 16 icon box before the label (gap 4).

| Size | Height | Horizontal padding | Use |
| --- | --- | --- | --- |
| Standard | 32 | 12 | General actions |
| Small | 24 | 8, Footnote text | Secondary inline actions (reset to defaults) |

| Style | Rest | Use |
| --- | --- | --- |
| Plain | No plate; appears on hover and press | Toolbars, inline rows, panel footers |
| Tinted | Card plate | Standalone buttons |
| Accent | Accent fill, white text; horizontal padding 16 | The single primary action on a surface |

### Icon button

Circle with a centred icon. Close, clear, page navigation, expand and media controls are all icon buttons.

| Size | Diameter | Icon | Use |
| --- | --- | --- | --- |
| Small | 24 | 16 icon box | Row ends, card corners, clear inside fields |
| Standard | 32 | 16 icon box | Toolbars, panel headers and footers, calendar month navigation |
| Large | 40 | 20 icon box | Media controls |

| Style | Rest | Use |
| --- | --- | --- |
| Plain | No plate; appears on hover and press | Most cases |
| Tinted | Card plate | Buttons that must remain visible (notification card close) |
| Raised | White disc (97%) with a soft shadow shifted 1 down, dark icon | Over images or window previews (Stage Manager close); hover 93%, press 84% |
| OnAccent | White 18%, hover 32%, white icon | Placed over an accent fill (buttons inside a selected row) |

Close buttons never use red.

### Switch

44 × 24 capsule, knob 20, inset 2. Off track is Track (overlaid with Hover on hover); on track is Accent. The knob is white (98%) with a 12% dark shadow edge underneath. On toggle, the knob slides to the other side on a 0.36 s curve with slight overshoot; on press, it stretches to 1.26× towards its destination.

### Check box and radio button

Check boxes and radio buttons share one shape: a circle 20 across, Card fill with a 1 Faint stroke when off, the accent when on; Hover is laid over it when hovered, and it shrinks to 0.92 when pressed.

| Control | When on | Use |
| --- | --- | --- |
| Check box | A white tick (12 icon box) | Multiple choice; a standalone on/off uses a switch |
| Radio button | A white dot 10 across | One of a few exclusive options that need a description; short options use a segmented control |

The label sits 8 to the right, in Body.

### Slider

| Part | Specification |
| --- | --- |
| Track | 4-tall capsule, Track |
| Fill | Text on glass, Accent on solid surfaces; Faint when disabled or muted (the knob remains when muted) |
| Knob | Diameter 20, white, identical to the switch knob |
| Hit target | Expands 8 above and below the track |

**Scrubber** is a slider without a knob: when seekable, hover thickens the track to 6 and reveals a diameter 12 knob at the playback position.

**Level bar** is the control centre's volume and brightness bar: a 24-tall capsule with a Track base, milky white fill, and a 16 icon box at its start.

### Field

| Part | Standard | Large |
| --- | --- | --- |
| Height | 40, capsule | 56, borderless (the top of the panel is the input bar) |
| Fill and stroke | Card fill, 1 Border stroke; Card Hover on hover; 1.5 Accent stroke when focused | None |
| Leading icon | 16 icon box, inset 12 from left, Subtext | 20 icon box, inset 16 from left, Subtext |
| Text | Body, gap 8 from icon | Title, gap 12 from icon |
| Placeholder | Faint | Faint |
| Caret | Accent, width 1.5, height matching the text line height, blinking at the system rate | Same |
| IME composition | Underline, width 1, Text | Same |
| Clear | Small icon button (×) on the right when non-empty, inset 8 from right | Same |

**Password** is also a field: text renders as dots, with a small icon button at the trailing edge to toggle visibility (eye / crossed eye).

**Rename in place** is also a field: no leading icon, height matching its context (a name under a tile, a folder title), still a capsule with Card fill, Accent stroke and caret; names under tiles are centred.

### Row

| Part | Specification |
| --- | --- |
| Height | Single-line 44 (Row M), two-line 56 (Row L); compact lists 40 (Row S) |
| Plate | State-driven; corner radius passed in by the container using the nesting rule |
| Padding | Horizontal 4 inside the plate |
| Leading column | Width 36, centred content: 24 icon box, diameter 36 round toggle, or 24 app icon |
| Text | Starts 12 to the right of the leading column; single-line Body; two-line Body Semibold and Footnote Subtext |
| Trailing | Value (Footnote Subtext), tick (16 icon box, Text), disclosure chevron (16 icon box, Subtext), switch, or small icon button; inset 12 from right |

### Tile

App tiles (Launchpad, Start menu, folders, tray, file stacks): on hover and press, a state plate appears behind the icon with corners concentric to the icon's corners; on press, the icon scales down to 0.92. A keyboard-selected tile shows a **focus ring**: a 1.5-wide accent outline outside the plate, concentric with it.

**Icon placeholder.** While an app icon is loading or missing, a Card Hover block of the same size is drawn in its place with corner radius 0.22 × side, centring a Faint icon from the icon set or the app name's initial.

### Drop target

Where a dragged element will land (folders, categories, page edges): 24% Accent fill with a 1.5 Accent stroke, fading in with proximity.

### Section header

Height 32, Footnote Semibold, Subtext, left-aligned with the text of the rows below.

### Chip

Standalone capsule for choosing one item in a set (Launchpad categories, Spotlight scopes): height 32, horizontal padding 12, Body; where space is tight (widgets), the compact size: height 24, horizontal padding 8, Footnote. Unselected: Subtext with state plate; selected: Accent fill, white Semibold text. Icon-only chips are 32 circles.

### Segmented control

A joined group of options: 32-tall capsule track with Card fill; the selected segment is a 28-tall capsule (concentric with the track), white fill with a 1 Accent stroke, gliding between options and resizing smoothly (Approach 16/s). Unselected segments use Subtext.

### Page dots

Diameter 8, step 16, horizontally centred. Colour transitions continuously from Track to Text by distance from the current page (mid-swipe, two adjacent dots are each half lit); a hovered dot is at least half lit. Hit target 16 × 32.

### Menu

Context menus, dropdowns and popup menus are the same control.

| Part | Specification |
| --- | --- |
| Frame | Radius 20, padding 4 (including the 1 stroke) |
| Menu item | 32-tall capsule (radius 16, concentric with the frame), Body, horizontal padding 12 |
| Icon column | 16 icon box, gap 8 to text |
| Tick | Checked items show a 16 icon box tick at the trailing edge, Text |
| Group header | Height 24, Footnote Semibold, Subtext |
| Separator | Height 8, centred Divider line |
| Width | 200–320 |

### Tooltip

Footnote, 24-tall capsule, horizontal padding 8, gap 4 from its owning element. Appears after 450 ms hover and disappears immediately on leave. Carries a 4 tail when pointing at a taskbar icon.

| Part | Specification |
| --- | --- |
| Fill | Opaque Solid: dark #1D1E23 where the owning surface uses light ink, light #F7F7FA where it uses dark ink |
| Text | Text (light or dark ink matching the fill); maximum width 320, wrapping with vertical padding 4 and radius 12 |
| Stroke and shadow | 1 Border; elevation 6 |

Menu bar tooltips, taskbar label tooltips, control centre button tooltips, truncated names in the Start menu and Launchpad, names in widgets, tray tooltips and Settings tooltips are all this control.

### Scrollbar

4-wide capsule, inset 4 from the container edge, Subtext 40%; widens to 6 on hover, Subtext 56% while dragging. Appears only during scrolling, hover or drag, fading out 0.45 s after stopping. Draggable hit width is 12.

### Card

Backing for a group of content: Card fill on glass; white fill with a 1 Border stroke on solid surfaces. Radius 24; when buttons or blocks sit at the corners, padding is 8 (including the stroke) and corner elements take radius 16; when holding only text and rows, padding is 16.

### Grouped list

A set of rows on a solid surface (pinned apps, menu bar entries and file stack locations in Settings): several rows inside one card.

| Part | Specification |
| --- | --- |
| Card | Radius 24, 1 Border stroke, no extra padding between rows and the card edge |
| Row | Height 56, horizontal padding 16; 40 leading column (32 app icon or 24 icon box), text starting 12 to the right of the leading column, Headline |
| Divider | 1 Divider between rows, left edge aligned with the text, right edge flush with the card edge |
| Trailing | Small icon buttons (move up, move down, remove) spaced by 4; drag handle is a 16 icon box vertical grip, Faint |

Rows show a state plate (with concentric corners) only when the row itself is clickable; rows holding only information and trailing buttons carry no plate.

### Ring

A ring showing a proportion (battery, Bluetooth device battery, system load): stroke = radius × 0.24, round caps; Track background ring, filled clockwise from top in Text, Accent or a function colour (Red for low battery, Green while charging). Holds a 24 or 32 icon box or a numeric value at its centre. Value changes transition on the Smooth spring.

### Badge

A count or dot overlaid on an icon's corner.

| Kind | Specification |
| --- | --- |
| Count | 16-tall capsule (a true circle for a single digit), horizontal padding 4, Caption Semibold white text; values above 99 show "99+" |
| Dot | Diameter 6, no text |
| Status dot | Diameter 8, placed before text to show running, saved or unsaved state |

- **Colour.** App unread counts and attention alerts use Red; Atrium's own counts (notification count, selection count) and unread notifications use Accent; status dots use Green for running or saved, Orange for unsaved, and Faint for idle.
- **Position.** Count and dot centres sit on the top-right corner of the icon's live area; counts extend up and right without leaving the screen.
- **Scaled surfaces** (taskbar): count height = max(16, icon × 0.44), with font size scaled in proportion.
- **Appearance.** Scales from 0.6 on the Pop spring while fading in over 160 ms. Attention dots pulse between 72% and 100% on a 1 s period.

### Tag

A small display-only capsule (Now Playing session "1/2", "New"): height 20, horizontal padding 8, Caption Semibold; Card fill with Subtext, or Accent fill with white text for emphasis. Interactive items use a chip or button, never a tag.

### Keyboard shortcut

Key labels (Enter, Ctrl + 1): height 20, horizontal padding 6, radius 4, Footnote, Card fill, Subtext; multiple keys spaced by 4. Descriptions sit beside the shortcut in Footnote Subtext.

### Avatar

Circle, 24 (inline) or 32 (bars and cards). Without an image, an Accent disc with a centred white Semibold initial at 0.45 × diameter.

### Swatch

A selectable colour: diameter 24 circle with a 1 Border stroke and 32 hit target. Selected swatches carry an outer 2-wide Accent ring (diameter 32, leaving a 2 gap). A custom colour uses the same swatch, showing a 16 icon box plus when unset and opening the colour picker inside a menu frame on click.

### Add tile

Appends a new item at the end of a grid or card set: same size and corner radius as sibling tiles, transparent fill, 1 dashed Border stroke (dash 4, gap 3), centred 24 icon box plus in Subtext. Card Hover fill on hover; scales down to 0.92 on press.

### Disclosure

A title row with a 16 icon box downward chevron (Subtext) at its trailing edge. On expand, the chevron rotates to point up while content height and opacity animate together over 240 ms Ease Out; collapsing reverses the motion.

### Activity indicator

| Kind | Specification |
| --- | --- |
| Spinner | 270° arc, diameter 16, 24 or 32 (inline, standard, large), stroke matching the corresponding icon box; Subtext; rotates at one turn per second |
| Progress bar | Slider without a knob: 4-tall capsule, Track base, completed fill Accent on solid surfaces and Text on glass |

- Spinners fade in 150 ms after an operation starts so fast operations never flash.
- When accompanied by text, labels such as "Loading…" use Footnote Subtext placed 8 to the right of the spinner; whole-panel waits centre spinner and text together.
- Use a progress bar whenever progress is known, never a spinner.

### Empty state

Shown centred in the content area when a list or panel has no items:

| Part | Specification |
| --- | --- |
| Icon | Optional, 32 icon box, Faint |
| Title | Row title size for the surface (Body on overlays, Headline in Settings), Semibold, Subtext |
| Note | Optional, Footnote, Faint, up to two lines, wrapping automatically |
| Action | Optional, one Tinted button |

Parts are spaced by 8, with 12 above the action button; the whole block keeps at least 24 from the container edges. Empty states never use Accent.

### Banner

Reports something that just happened (save failed, switched to administrator mode).

| Part | Specification |
| --- | --- |
| Frame | Card: Card fill, 1 Border stroke, radius 16, padding 16 horizontal and 12 vertical, maximum width 760; elevation 8 |
| Leading icon | 20 icon box: Accent info circle for info, Green tick for success, Orange info circle for warning, Red info circle for error |
| Text | Body Semibold title followed by Body Subtext message, wrapping as needed |
| Close | Trailing small icon button (×) |

- Appears centred at the top of the workspace, dropping 8 from above and fading in over 240 ms Ease Out; dismisses with a 160 ms fade out.
- Success and info banners auto-dismiss after 4 s, pausing while the pointer rests over them; warnings and errors stay until closed.
- Only one banner shows at a time; a new banner replaces the current one.

**Inline notice** is a banner without a card: a 16 icon box and Footnote text placed beneath the related control, Red for errors and Subtext otherwise. Notices inside panels (Wi‑Fi connection failed, location permission) use inline notices.

### Dialog

Asks the user to confirm or choose before continuing. Used in Settings; native overlays never open dialogs and use menus or in-panel buttons for confirmation instead.

| Part | Specification |
| --- | --- |
| Frame | Width 400–560, radius 24, Card fill, 1 Border stroke, padding 24; elevation 12 |
| Backdrop | 32% black scrim over the rest of the window |
| Title | Title (Semibold font file), Text |
| Content | Body Subtext; may hold a list or check boxes |
| Buttons | Bottom-right row, height 32, gap 8; the primary action is the single Accent button, others are Tinted; gap 24 below content |

- Title, content and buttons are spaced by 12 and 24.
- Enter triggers the primary action; Esc closes the dialog.
- Entrance and exit match popups: Pop spring scaling from 0.92 with fade in; close scales to 0.95 and fades out.

---

## Implementation

| Control | Native (`native/core/ui/kit.h`, `kit::`) | Settings UI (styles / classes) |
| --- | --- | --- |
| States | `States` (one per surface, tracking hover and press progress by id), `Plate`, `PressScale`, `DisabledContent`, `RippleColor` | Visual states of each style |
| Button | `Button`, `ButtonWidth` | `Button` styles: default, `PrimaryButtonStyle`, `ResetButtonStyle`, `CardButtonStyle` |
| Icon button | `IconButton` | `IconButtonStyle`, `SmallIconButtonStyle` and `IconView` |
| Switch | `Switch` | `SwitchStyle` |
| Check box and radio button | `Checkbox` | `CheckBox` style, `RadioButton` (WinUI default style) |
| Slider, Scrubber, Level bar | `Slider`, `Scrubber`, `LevelBar` | `SliderStyle` |
| Field | `Field` (search, password, rename in place) | `FieldStyle`, `SearchFieldStyle` |
| Row, Section header | `Row`, `SectionHeader` | `MenuRowStyle`, `SearchRowStyle`, `SectionStyle` |
| Tile, Icon placeholder, Drop target | `Plate`, `IconPlaceholder`, `FocusRing`, `DropTarget` | — |
| Chip, Segmented control | `Chip`, `ChipWidth` | `SegmentTrack` and `SegmentStyle` |
| Page dots | `PageDots` | — |
| Menu | `GlassMenu` | `AtriumFlyoutStyle`, system menu style, `G3ComboBoxTemplate` |
| Tooltip | `Tooltip`, `TooltipSize`, `TooltipWidth` | `ToolTip` style |
| Scrollbar | `Scrollbar` | `ScrollBar` style |
| Card | `Card` | `TileStyle`, `GroupStyle`, `CardButtonStyle` |
| Grouped list | — | `GroupStyle`, `PinItemStyle`, `ListReorderButtons` |
| Ring | `Ring` | — |
| Badge | `BadgeCount`, `BadgeDot`, `BadgeDotAt`, `StatusDot`, `DrawCountBadge` | — |
| Tag | `Tag`, `TagWidth` | `TagStyle`, `TagTextStyle` |
| Keyboard shortcut | `Keycap`, `KeyHints` | `KeycapStyle`, `KeycapTextStyle` |
| Avatar | `Avatar` | — |
| Swatch | — | `SwatchButtonStyle` |
| Add tile | `AddTile` | — |
| Disclosure | — | `DisclosureAnimator` |
| Activity indicator | `Activity`, `ActivityLabel` | `ActivityRingStyle` |
| Empty state | `EmptyState` | `EmptyTitleStyle`, `EmptyNoteStyle` |
| Banner | — (native uses inline notices) | `BannerBar` |
| Dialog | — | `AtriumDialogStyle`, `G3ContentDialogTemplate` |

Previews in Settings that mirror native surfaces (Start menu, Launchpad, Spotlight, control centre, Now Playing, calendar, Stage Manager) use `SceneKit` (`settings/Atrium.Settings/SceneKit.cs`), which maps one-to-one with `kit::` and draws colours from the same ink table (`PanelInk`).

Values on both sides come from the design tokens (`control` in `design-tokens.json`); no control sizes, corner radii or opacities appear in surface code.
