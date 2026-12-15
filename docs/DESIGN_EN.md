# Atrium Design Guidelines

Version 3.1 · December 2026 · [简体中文](DESIGN.md)

Atrium is an interface layer over the Windows desktop: menu bar, taskbar, popups, Stage Manager, Launchpad, Spotlight, widgets, and Settings to configure them. This specification defines their shared design language. Every surface uses the same grid, type scale, colour system, material, shape, icon set and motion system. New surfaces draw values from here first; when no value fits, update this specification instead of inventing a one-off number.

---

## Principles

**Defer to content.** Glass is the medium that carries content, not the content itself. Ink switches automatically with the brightness behind the glass; highlight, dispersion and shadow stay within limits that keep text legible over any wallpaper.

**Move like real objects.** Animations are interruptible at any point, redirecting from the current position with the current velocity towards the new target. Motion advances in real time, independent of refresh rate.

**Treat like things alike.** Elements of the same kind share one curve, one corner radius, one type size and one icon drawing. Consistency comes from rules, not per-surface adjustments.

---

## Foundations

### 1 Grid and Spacing

**Units.** Dimensions are in DIP: 1 DIP = 1/96 inch, or 1 pixel at 100% scale; rendering multiplies by the display's scale factor. Time is in milliseconds (ms) or seconds (s).

**4 DIP grid.** Independent dimensions—margins, spacing, row heights, control heights and panel widths—are multiples of 4.

**Spacing scale.** Spacing takes only values from the table below.

| Name | Value | Use |
| --- | --- | --- |
| Micro | 2 | Focus ring offset, tight paired lines, optical compensation inside an icon box |
| XS | 4 | Tight pairs: an icon and its numeral, small icon and text; menu padding |
| S | 8 | Sibling elements in a group, gaps between cards in a panel, icon and text in single-line lists |
| M | 12 | Gap between a panel and the bar, module panel padding, large icon beside two-line text |
| L | 16 | Content panel and widget padding, gaps between widgets |
| XL | 24 | Screen safe margins, outer margins of large panels, gaps between top-level sections |
| XXL | 32 | Page-level margins, gaps between large controls |
| XXXL | 48 | Full-screen overlay safe areas, empty-state spacing |

**Derived values.** Dimensions computed by rule are not constrained to the grid, but must be expressible as a formula, for example:

- Taskbar icon = bar height / 2
- Nested corner radius = outer corner radius − padding (§6)
- Grid cell width = (container width − 2 × padding − (columns − 1) × gap) / columns
- Font metrics: baseline, line box, cap height

The outer margin reserved around glass for shadows (14) belongs to the render surface and does not take part in layout.

### 2 Typography

#### Typeface

Interface text uses **MiSans**, a unified CJK and Latin design whose tracking and baselines align naturally. The font ships with Atrium, loads privately inside Atrium, and is not installed to the system. Missing glyphs (rare characters, emoji) fall back to system fonts; if the font files are absent, text falls back to Segoe UI Variable and the system Chinese font.

MiSans weights run one step lighter than their file names. Atrium uses only three files, named by their actual weight:

| Weight | File | OS/2 | Use |
| --- | --- | --- | --- |
| Regular | MiSans Medium | 380 | Body text, row titles, large display numerals |
| Medium | MiSans Demibold | 450 | Emphasis, section titles, small text on glass, numeric values |
| Semibold | MiSans Semibold | 520 | Page titles, headings, clocks, large percentages |

Synthetic bold is prohibited. Input method glyphs (中, あ, 가, A, a) are built-in vector outlines; see §7.

#### Type Scale

Eight steps. Line heights snap to the 4 DIP grid: sizes 20 and below use ⌈size × 1.33⌉₄ (never less than MiSans's 1.326 em line box); larger sizes use round₄(size × 1.25).

| Style | Size / Line height | Weight (Standard / Emphasis) | Use |
| --- | --- | --- | --- |
| Caption | 11 / 16 | Regular / Semibold | Timestamps, badges, lunar dates, weekday headers |
| Footnote | 12 / 16 | Regular / Semibold | Secondary notes, subtitles, tooltips, icon labels |
| Body | 13 / 20 | Regular / Semibold | Body text: menu bar, panels, menus, lists, buttons, multi-line notes |
| Headline | 15 / 20 | Regular / Semibold | Card, section and notification titles; row titles in Settings |
| Title | 20 / 28 | Semibold | Primary panel headings, Spotlight input and answers |
| Large Title | 28 / 36 | Semibold, tracking −1% | Settings page titles, large widget values |
| Display | 36 / 44 | Semibold | Large percentages, calendar day numbers |
| Hero | 48 / 56 | Regular | Primary temperature, digital clock |

Overlays are glanceable surfaces and use Body for main text; Settings is a window read at leisure and uses Headline for row titles. Text that scales with its container (taskbar clock: time = bar height × 0.25, date = bar height × 0.19; clock dial numerals by radius) is a derived value.

#### Rules

- Use at most three type sizes on a single surface. Establish hierarchy with ink first (primary, secondary, faint), then size, and weight last.
- Numerals are always tabular: clocks, volume, battery and counters never jitter horizontally as digits change. Reserve width for changing numerals using their widest sample.
- On glass, Regular at Body and below steps up to Medium and sits over an inverted halo; neither applies on solid backgrounds.
- Do not use all-caps or expanded tracking for Chinese. Truncate with an ellipsis at character granularity.

### 3 Colour

#### Ink

Interface opacities take only values from the table below. Light ink sits on dark backgrounds; dark ink sits on light backgrounds.

| Name | Light ink | Dark ink | Use |
| --- | --- | --- | --- |
| Text | White 96% | #111317 92% | Primary text, icons |
| Subtext | White 76% | #111317 66% | Secondary text |
| Faint | White 56% | #111317 46% | Off, disabled, placeholders |
| Track | White 28% | #111317 22% | Unfilled slider track, unlit signal bars, unselected page dots |
| Divider | White 24% | Black 12% | Dividers |
| Hover / Press | White 20% / 28% | Black 10% / 16% | Hover and pressed plates |
| Card / Card Hover | White 8% / 20% | Black 5% / 10% | Cards and hovered cards |
| Border | White 30% | Black 10% | Strokes and borders |
| Halo | Black 32% | White 35% | Halo behind text on glass |
| Ripple | White 22% | White 60% | Click ripple |

**Automatic switching.** Luminance behind the glass (after blending in the tint) determines the ink:

> L = 0.2126 R + 0.7152 G + 0.0722 B (sRGB values, 0–1)

Ink switches to dark when L > 0.50 and back to light when L < 0.42; between the two thresholds it holds steady to avoid flickering near the boundary. Switching fades over 450 ms with Ease Out. Ink is decided per region: on the same bar, the clock and icons may use opposite inks.

**Monochrome icons follow ink.** Tray icons made of a single colour (white or black) follow the same rule as text: white icons turn dark on light glass, and black icons turn light on dark glass. Icons with a coloured badge recolour only their neutral part. Square icons with their own backing plate and two-tone icons with a black outline on a white fill remain unchanged.

#### Accent and Function Colours

| Name | Value | Use |
| --- | --- | --- |
| Accent | #0A84FF; hover #2490FF, pressed #0072E0 | Selection, active state, links, progress, Atrium's own counts; the sole global accent, independent of the system |
| Red | #FF453A (dark background) / #E0352B (light background) | Low battery while not charging, errors, app badges and attention dots |
| Orange | #FF9F0A | Airplane mode on, warnings, unsaved |
| Green | #30D158 | Charging, success, running, saved |
| Indigo | #5E5CE6 | Do Not Disturb on |
| Pink | #FF375F | Favourited (Now Playing heart) |

Function colours apply only to the cases listed in the table; control centre modules other than airplane mode and Do Not Disturb use Accent when on. Content on Accent or a function colour is white, its secondary text white 80%.

#### Solid Surfaces

Settings and opaque backings (the stand-in colour before glass is ready, tooltips) do not use glass; they use the solid colours below, switching with Windows' light and dark modes.

| Name | Light | Dark | Use |
| --- | --- | --- | --- |
| Page | #F5F5F7 | #1C1C1E | Window background |
| Card | #FFFFFF | #2C2C2E | Cards |
| Card Stroke | Black 6% | White 8% | Card strokes |
| Tile Active | #F3F7FF | #32363E | Card currently being adjusted |
| Separator | #E8E8ED | #3A3A3C | Dividers |
| Ink / Secondary / Tertiary | #1D1D1F / #6E6E73 / #A1A1A6 | #F5F5F7 / #A1A1A6 / #6E6E73 | Primary, secondary and tertiary text |
| Fill / Hover / Pressed | #E8E8ED / #DDDDE3 / #D2D2D8 | #3A3A3C / #48484A / #545456 | Button and field fills and their states |
| Hover / Press (transparent) | Black 4% / 8% | White 6% / 10% | State plates for rows and menu items |
| Segment Selected | #FFFFFF | #636366 | Selected segment of a segmented control |
| Solid | #F7F7FA | #1D1E23 | Opaque panel stand-in fill, tooltips |

#### Other Fixed Colours

| Name | Value | Use |
| --- | --- | --- |
| Acrylic | #F0F0F0 / #1E1E20, opacity 44% | Menu bar light and dark styles (§11) |
| Scrim | Black 45% (Launchpad), black 32% (dialogs); #F5F5F5 / #141414 62% (window peek) | Overlays content to highlight the surface in front |
| Level bar | Fill #FAFBFD, icon #404650; 0.75 #454A55 outline on light glass | Control centre volume and brightness |

Colours for data graphics and effects such as weather and the Moonrise Buoy are specified in their own sections (§12, §13, §16). Every colour value lives under `color` and `surface` in `design-tokens.json`; code defines no separate colour constants, except simulated app icons, album art and illustrative artwork in Settings previews.

**Contrast.** Primary and secondary text maintain at least 4.5 : 1 contrast against the average colour behind the glass. Contrast is achieved through the halo and automatic ink switching, not by reducing glass transparency.

### 4 Material

Atrium has one glass. Bars, popups and widgets share one shader and one parameter set so the desktop reads as a single material.

| Preset | Transparency | Blur | Refraction | Edge width | Dispersion | Highlight | Shadow | Tint |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Liquid (default) | 0.95 | 0.5 | 30 | 24 | 0.3 | 0.8 | 0.3 | White |
| Frosted | 0.80 | 1.0 | 6 | 10 | 0.04 | 0.45 | 0.3 | #F5F5FA |

All surfaces inherit the global material by default. The taskbar, start menu, Launchpad, Spotlight and widgets may each override it independently. Before the glass is ready (within the first 300 ms after opening), a panel stands in with a solid colour derived from the tint, then swaps to glass once ready.

### 5 Elevation and Shadows

#### Layers

The interface is ordered into seven layers from bottom to top. Higher layers may occlude lower layers; lower layers never occlude higher layers.

| Layer | Contents | Rules |
| --- | --- | --- |
| Desktop | Wallpaper, widgets | Below all application windows |
| Window | Application windows | |
| Side | Stage Manager | Above windows; steps aside when a window is maximised or fills the screen |
| Bar | Menu bar, taskbar | Above windows; steps aside for full-screen apps and games |
| Panel | Popups, notifications, window previews, Launchpad, Spotlight | Above bars, emerging from a bar or the centre of the screen |
| Overlay | Context menus, name bubbles, tooltips | Above panels, following the pointer or owning element |
| Motion | Dragged elements, flying window snapshots | Exists only during animation, then returns to its owning layer |

#### Shadows

Glass has one shadow, determined by elevation height h:

> Downward offset 0.16 h, decay scale 0.34 h, vanishing completely at distance h from the outline; peak opacity equals the material's shadow value (default 0.3).

| Element | h |
| --- | --- |
| Tooltip | 6 |
| Small buttons on panels (Clear notifications) | 8 |
| Popups, notifications, Stage Manager | 12 |
| Widgets | 14 |

Application icons on the bar cast their own drop shadow: blur radius 1.6, downward offset 1.2, opacity 38%; while dragging, blur deepens to 3.2, downward offset 2.7, opacity 50%. Stage Manager window cards cast a shadow offset 6 downward. Opaque Colour widgets (rendered without glass) have a soft outer shadow offset 2 downward.

Shadows indicate elevation only—never selection, emphasis or grouping.

### 6 Shape

#### Corner Radius Scale

Fixed corner radii take only 4, 8, 12, 16, 24 and capsule (height / 2); all other radii are derived by nesting. Except for capsules, corner radius never exceeds short side / 3.2.

| Element | Corner radius |
| --- | --- |
| Bar | User setting, default capsule (bar height / 2), not exceeding bar height / 2 |
| Popups | Matches the bar, clamped between 8 and bar height / 2 |
| Control centre modules | min(panel radius, 24): modules are separate panes of glass and do not use nesting |
| Widgets, Launchpad, Spotlight | 24 |
| Window preview | 16; cards 8 |
| Menus (context menus, dropdown lists, flyout menus) | 20; menu items 16 |
| Sub-blocks and photos inside cards | 8–12, not exceeding container radius minus padding |
| Menu bar hover plate | 4 |
| Capsule controls (buttons, switches, sliders, segments, tags, tooltips) | height / 2 |
| Tray icon plate | clamp(R − m − 2, 4, 12), where R is panel radius and m is padding |

#### Nesting

When a rounded rectangle sits inside another rounded rectangle, their corner centres align:

> r_inner = max(r_outer − padding, 4)

Choose outer radii and padding so that r_outer − padding ≥ 4; an inner corner is never blunter than its outer corner.

#### Continuous Curvature

Every rounded corner Atrium draws is a continuous profile with third-order curvature continuity (G3), eliminating abrupt curvature jumps where straight edges meet corners. Capsules use the same profile; true circles use the circle equation; R = 0 is a deliberate square corner.

**Profile.** Let R = min(target radius, short side / 2) and transition length L = min(1.6 R, short side / 2). In a corner's local coordinates, the contour is

> F(x, y) = f(x / L) + f(y / L) − 1 = 0,  f(t) = t⁴ / (a + (1 − a) t²)

where a is fixed by matching the 45° inset of a circular arc of radius R:

> v = 1 − (1 − 1/√2) R / L,  a = max(0.02, (2v⁴ − v²) / (1 − v²))

When space is constrained, L shrinks and a stays positive.

**Continuity.** f(0) = f′(0) = f″(0) = f‴(0) = 0, and f′(1) = 2(1 + a) > 0. By the implicit function theorem, at the join with the straight edge y = 1 − x⁴ / (2a(1 + a)) + O(x⁶), so y′ = y″ = y‴ = 0: curvature κ = 0 and dκ/ds = 0, matching the straight edge.

**Nesting and strokes.** Inner and outer contours use the same equation, with the inner radius equal to the outer radius minus the padding or stroke width.

**Glass merging.** Where two panes of glass merge, they use a C³ smooth minimum P: P(1) = 1/2, P′(1) = 1/2, P″(1) = P‴(1) = 0, P(0) = 1/4.

### 7 Icons

#### Icon Box

Monochrome icons sit inside five icon box sizes. Each size defines a live area (maximum ink extent), four keyline shapes, and a stroke matching text at that scale.

| Icon box | Live area | Square | Circle | Portrait | Landscape | Stroke | Use |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 12 | 10 | 8 × 8 | Ø10 | 8 × 10 | 10 × 8 | 1.25 | Round badges up to diameter 16 |
| 16 | 14 | 12 × 12 | Ø14 | 10 × 14 | 14 × 10 | 1.5 | Menu bar, menus, buttons and text fields |
| 20 | 16 | 14 × 14 | Ø16 | 12 × 16 | 16 × 12 | 1.75 | Panel rows, tray, Settings sidebar |
| 24 | 20 | 18 × 18 | Ø20 | 16 × 20 | 20 × 16 | 2 | Control centre modules, Spotlight, large controls |
| 32 | 28 | 24 × 24 | Ø28 | 22 × 28 | 28 × 22 | 2.5 | Large icons in widgets and control centre |

- **Stroke matches weight.** Body on glass is Medium, whose vertical stem at size 13 is about 1.55; the 16 box therefore uses a 1.5 stroke to match adjacent text, stepping up with larger boxes.
- **Classify by keyline.** Square-dominant shapes (magnifier) use square; circular shapes (weather) use circle; tall shapes (Bluetooth) use portrait; wide shapes (Wi‑Fi) use landscape.
- **Wide.** Shapes with an aspect ratio above 1.35 (battery) sit in a 24 × 16 wide box with a maximum ink extent of 22 × 12.
- **Sparse shapes may use the live area.** A few thin bars, lines, or hollow outlines read too light within a keyline and may extend to the live area (now playing's five bars 14 × 14, control centre switches 14 × 12). Hollow interiors must be wider than the stroke so they do not fill in at small sizes.
- **Solid elements** (bars, knobs) have a minimum width of 1.5.
- **Redraw proportionally; never stretch.** When a shape's proportions differ from a keyline, redraw it rather than scaling non-uniformly.

Coloured application icons follow a separate scale: tray 20, Spotlight and lists 24, start menu 32 / 40 / 48 / 64, taskbar = bar height / 2.

#### Icon Set

All monochrome icons come from Atrium's own icon set; no icon fonts are used.

**Grid.** Every icon is drawn on a 24 × 24 grid with paths inside 3–21 (full span 18), stroke 2, round caps and round joins.

**Scaling.** In a given icon box, the grid scale factor is

> k = (live area − stroke) / 18

Full-span paths plus their stroke fill the live area exactly: 0.486 for 12, 0.694 for 16, 0.792 for 20, 1 for 24, and 1.417 for 32. Stroke takes the size's own value and is not scaled by k.

**Alignment.** Icons align by grid centre to icon box centre so related states (volume levels) keep their main body fixed. Where layout follows ink extent (menu bar), icons align by ink centre instead.

**Metaphors.** Functional icons keep metaphors familiar to Windows users while unifying their drawing style:

| Function | Shape |
| --- | --- |
| Screenshot | Scissors |
| Screen recording | Ring with a filled dot |
| Stage Manager | Two overlapping windows |
| Dark mode, Sleep | Moon |
| Notifications / Do Not Disturb | Bell / crossed bell |
| Wired network / Offline | Monitor with network plug / monitor with cross |
| Volume | Speaker with one, two or three waves; muted is speaker with cross |
| Brightness | Circle with eight rays |
| Restart / Sync, Scanning | Single clockwise arrow / two arrows |
| Back | Arrow |
| All apps | Four squares, or a list with squares |

**Filled icons.** Icons are always outlined, with two exceptions: a favourited heart (indicating state) and the screen-recording dot. Active toggles are shown by a filled background, not by swapping to a solid icon.

**Editing and adding.** When an icon crowds at a given size or clashes with its neighbours, edit its master—never override size, offset or stroke width at a call site. Draw new icons on this grid and stroke and add them to the icon set.

#### Code-Drawn Graphics

System graphics that have no static shape in the icon set or change continuously with state are drawn in code, sharing the same icon box, keylines and strokes:

Wi‑Fi fan (signal bars), battery (charge level and charging bolt), input method glyphs, control centre switches, rate arrows, now playing bars, playback controls (play, pause, previous, next) and weather.

Status rings, progress rings, clock dials and sparklines are data graphics, not icons.

**One drawing per graphic.** Wi‑Fi and battery use the same drawing everywhere; speaker and charging bolt use the same icon from the icon set everywhere. Rate arrows have one geometry: height = cap height of adjacent text (font size × 0.748), width = height × 0.7, stroke = height × 1.5 / (13 × 0.748), which equals 1.5 beside Body.

#### Input Method Glyphs

中, あ, 가, A and a share one em: the ink height of 中 equals the square keyline (12 in the 16 box, em = 12 / 0.92). The five glyphs keep their natural relative sizes; the entry reserves the width of the widest glyph (가) so the row does not shift when switching input methods.

### 8 Motion

#### Principles

1. **Interruptible.** Redirecting starts from the current position with continuity; velocity-based springs carry their current velocity into the new target.
2. **Frame-rate independent.** Springs advance analytically and asymptotic transitions advance exponentially; at 60 Hz, 144 Hz or across dropped frames, position at any given instant is identical.
3. **Driven by the compositor.** Popup scale and fade run on the system compositor so transitions stay smooth even when the UI thread is busy.
4. **No linear curves.** Visible translation, scaling and opacity fades never use linear curves; linear applies only to quantities that genuinely progress at constant speed (countdowns, progress).
5. **Exits are faster than entrances.** Entrances use springs or Ease Out; exits use a shorter Ease Out without bounce.

#### Springs

Springs are specified by response (undamped period in seconds) and bounce (1 − damping ratio ζ). For unit mass:

> stiffness k = (2π / response)²,  damping c = 4π (1 − bounce) / response

| Name | Response | Bounce | Damping ratio ζ | Use |
| --- | --- | --- | --- | --- |
| Pop | 0.36 s | 0.38 | 0.62 | Popup entrance, scaling 0.92 → 1: first reaches target at ~155 ms, peaks at 1.0067, settles within 0.6 s |
| Smooth | 0.48 s | 0.23 | 0.77 | Status ring fill (battery, volume, brightness) |
| Settle | 0.60 s | 0 | 1.0 | Notification stack snap after scrolling |

Pop uses a higher bounce because its travel is only 8%: the peak overshoots the target by just 0.67%, conveying crisp pop-in energy without visible oscillation.

#### Easing Curves

| Name | Formula | Use |
| --- | --- | --- |
| Ease Out | 1 − (1 − t)³ | Fades, page switches, staggered list entrances, ink transitions |
| Ease Out Back(s) | 1 + (s + 1)(t − 1)³ + s(t − 1)² | Entrances with subtle overshoot: start menu tiles (s = 1.5), bar reveal (s = 1.2) |
| Ease In Out | ½ − ½ cos(πt) | Auto-hiding bar sliding off screen |
| Approach(r) | x ← x + (target − x)(1 − e^(−r·dt)), time constant 1/r | Pointer-following states: hover 20/s in, 11/s out; press 30/s; bar shifts 14/s |

#### Durations

| Scenario | Duration | Curve |
| --- | --- | --- |
| Hover plate appear / disappear | ~115 / 210 ms to 90% | Approach 20/s / 11/s |
| Popup open | 160 ms fade in alongside scale | Ease Out + Pop |
| Popup close | 130 ms scale to 0.95, 120 ms fade out | Ease Out |
| Staggered list entrance | 240–260 ms per item, 12–14 ms stagger | Ease Out |
| Control centre page switch | 320 ms | Ease Out |
| Calendar month switch | 260 ms | Ease Out |
| Widget snap to grid, resize | 240 ms | Ease Out |
| Notification dismiss | 340 ms | Ease Out |
| Click ripple | 520 ms (panel) / 720 ms (bar), opacity decays as (1 − t)² | Ease Out |
| Ink transition | 450 ms | Ease Out |
| App launch icon hop | Single 480 ms hop, height 0.32 × icon | sin² (zero velocity at lift-off and landing) |
| Status ring showing volume or brightness | Holds 1500 ms | Approach 12/s |

Direct responses to input (hover, press, expand) complete within 100–350 ms. Durations over 500 ms are reserved for ambient changes (ink fades) and never block the user's next action.

### 9 States

Every interactive element uses the same set of states. Transitions between states follow the curves in §8 and are interruptible at any time.

| State | Appearance | Transition |
| --- | --- | --- |
| Hover | Plate uses Hover (light ink 20% / dark ink 10%); cards use Card Hover | Approach 20/s in, 11/s out |
| Pressed | Plate deepens to Press (28% / 16%) | Approach 30/s |
| Selected, On | Uses Accent: sidebar items and options are accent capsules with white text; control centre modules fill 85% with white text and icons; segmented controls use a white capsule with an accent stroke | Ease Out |
| Disabled | Text and icons use Faint; ignores hover and press | |
| Keyboard focus | A 1-wide accent ring along the control's outline, lined inside by a 1-wide stroke of the page background, its corners concentric with the control; shown only when focus moves by keyboard | |
| Dragging | Element scales to 1.08 following the pointer with a deeper shadow; neighbouring elements make room | Approach 22/s |

Taskbar icons add their own deformation on top: hover scales to 1.06 and lifts 1.5 (replaced by the magnification wave when magnification is on); press shrinks 8%; drag scales up 8% and lifts 2.

When multiple states apply simultaneously, precedence is Disabled > Dragging > Pressed > Selected > Hover. Hovering a selected element overlays Hover on top of Accent.

### 10 Layout

#### Row Heights

| Name | Height | Use |
| --- | --- | --- |
| Row XS | 32 | Menu items, window preview headers, section headers |
| Row S | 40 | Spotlight results, Settings sidebar items, Launchpad search field |
| Row M | 44 | Control centre and calendar list rows and footers, start menu All apps rows |
| Row L | 56 | Two-line rows (title and note), panel headers, Spotlight input field, Settings list rows |
| Row XL | 72 | Control centre modules and slider cards |

#### Panel Structure

Popups fall into three types, each with its own padding:

| Element | Value |
| --- | --- |
| Menu padding (context menus, tooltips) | 4 |
| Module padding (control centre, notifications, tray) | 12 |
| Content padding (calendar, now playing, Spotlight, widgets) | 16 |
| Gap between cards and modules | 8 |
| Gap to bar | 12 |
| Right-hand panel width (control centre, calendar, now playing) | 336; notifications 384 |

#### Hit Targets

- Primary controls (bar icons, switches, list rows) have hit targets of at least 40 × 40.
- Secondary controls may be drawn smaller, but their hit target is at least 32 × 32; never less than 24 × 24 under any circumstance.
- Sliders extend their hit target by 8 above and below the track.
- Entries flush with a screen edge extend their hit target to the screen edge so screen corners remain clickable.

---

## Components

### 11 Menu Bar

A 24-tall strip along the top of the screen. On the left sit the three titles Atrium, Settings and Files; on the right sit status entries, with kept app icons to the left of the status entries.

#### Vertical: One Centreline, One Baseline

| Metric | Value |
| --- | --- |
| Bar height | 24 |
| Centreline | y = 12: cap-height midpoint of text, centres of icon boxes and keylines, and centre of hover plates all lie on this line |
| Baseline | y = 12 + 13 × 0.748 / 2 ≈ 16.86, shared by all text on the bar |
| Icon box | 16 × 16, top edge y = 4 |
| Hover plate | y = 2–22, corner radius 4; vertical inset snaps to whole pixels so top and bottom stay symmetrical at every scale |

12 × 1.25, 1.5, 1.75 and 2 are all integers, so the centreline lands on whole physical pixels at standard display scales.

#### Horizontal: 8 on Each Side, Contiguous Entries

| Metric | Value |
| --- | --- |
| Entry width | content width + 2 × 8; adjacent plates touch edge to edge, leaving 16 between visible contents |
| Icon content width | its ink width: horizontal layout follows ink extent while the icon box handles vertical alignment |
| Screen edge | 8: outermost content sits 16 from the screen edge |
| Icon and its numeral | 4 (weather, battery) |
| Groups within an entry | 8 (download and upload in network speed; CPU, GPU, RAM) |

#### Text and Icons

- One text style only: Body 13, Medium. Smaller text and line wrapping are prohibited. Hierarchy uses ink alone: disconnected network speed uses Faint; CPU and similar labels use Subtext.
- Dynamic entries reserve width for their widest sample: the clock replaces digits with 0, network speed measures against "1023 KB/s" and "99.9 MB/s", and CPU and similar metrics measure against "100%".
- Icons use the 16 box, with ink width determining entry width: magnifier 14 × 14, Bluetooth 8.4 × 12.6, wired network 14 × 13.7, airplane 14 × 12.5, Wi‑Fi 13.3 × 10, weather Ø14, battery 22 × 12, tray chevron 9.8 × 5.7, app icons 14 tall and at most 22 wide.
- Control centre icon: two outlined capsules 5.5 tall with a 1 gap (14 × 12), each containing a solid knob of diameter 4—top left, bottom right—inside the stroke centreline.
- Now playing: five bars, 14 × 14, bar width 1.75.
- Network speed: "↓ 1.8 MB/s  ↑ 12 KB/s" on one line, values left-aligned directly after their arrows.
- Tooltip: the control library's tooltip, 4 from the bar.
- When a kept app has new messages, the control library's attention dot (Red, pulsing) appears at the top-right corner of its icon.

#### Styles

| Style | Fill | Ink |
| --- | --- | --- |
| Transparent (default) | No fill, halo behind text | Switches automatically with backdrop brightness, decided per entry |
| Light | Acrylic #F0F0F0 (44%), 0.5 bottom Divider | Dark ink |
| Dark | Acrylic #1E1E20 (44%), 0.5 bottom Divider | Light ink |

Optional monochrome mode desaturates app and tray icons to match text ink. The menu bar steps aside while a full-screen app runs; resting the pointer at the top edge slides it out, retracting 450 ms after the pointer leaves by more than 8.

#### Popups

Panels opened from menu bar entries share the same glass and structure as the control centre: weather opens the weather page (§13), network speed opens the network page (the contents of the Medium network widget), and other entries follow their respective sections.

### 12 Taskbar

#### Dimensions

Convert screen resolution to logical width W = horizontal pixels / scale factor, then choose default dimensions by W:

| Logical width W | Bar height | Icon | Bottom margin | Magnification |
| --- | --- | --- | --- | --- |
| < 1280 | 52 | 26 | 8 | 1.5 |
| 1280–1679 | **60** | **30** | **12** | **1.7** |
| 1680–2399 | 64 | 32 | 12 | 1.7 |
| ≥ 2400 | 68 | 34 | 16 | 1.6 |

- Icon = bar height / 2, with bar height / 4 around it; at 100% scale, icons are never smaller than 24.
- Bar height is roughly 6% of logical screen height and never exceeds 7%.
- Magnified icons never exceed 2 × bar height: larger screens use lower magnification.
- Icon spacing is adjustable (2–40, default 4). When apps no longer fit, spacing tightens first, then plates narrow, and an overflow entry is used last.
- These values are defaults; user settings take precedence.

#### Entries

- Tray, notifications, overflow and similar entry icons: live area = icon square × 0.54, stroke = live area × 1.5 / 14.
- **The status entry is a single unit**, offered in ring and system-icon styles with fixed internal proportions; do not alter individual elements in isolation. Volume and brightness in the ring centre, the small speaker in the gap, wired network and airplane are drawn at em size: width em, stroke em / 16; ring centre em = ring size × 0.40, gap × 0.22, network × 0.62.
- **Alerts.** When an app requests attention, its plate lights up white at 34%, pulsing between 34% and 56% on a 1 s period for the first 4 s, then staying lit until the app comes to the foreground. Optional alert bounce: three hops when the alert begins.
- **Show Desktop** (optional): a thin vertical line at the right end of the bar, 46% of bar height tall and 1 wide, in a slot max(10, icon × 0.45) wide.
- **Name bubble:** the control library's tooltip, with a 4 tail pointing at the icon, 8 from the icon; appears after 450 ms hover.
- **Badges:** App unread counts use the control library's count badge (Red); the notifications entry uses Accent; height = max(16, icon × 0.44).
- **Running indicator:** Dot beneath the icon, diameter 4.6 for the active window and 3.8 for others (Text and Faint); white when requesting attention.
- **Hover:** Plate and magnification follow the control library's state rates (20/s in, 11/s out).

#### Status Entry

Ring style:

| Part | Specification (h is the icon square) |
| --- | --- |
| Ring | Radius 0.44 h, stroke max(1.5, 0.07 h), round caps; 64° bottom gap, spanning 296° |
| Background ring | Track; halved when muted while showing volume |
| Fill | Battery level; Red when low and not charging. Switches to the volume or brightness value while adjusting, transitioning on the Smooth spring |
| Centre | Wi‑Fi fan (radius 0.372 h), wired network or airplane (em = 0.62 h) |
| Bottom gap | Charging bolt (0.17 h × 0.26 h) while charging; small speaker (em = 0.22 h) permanently on desktops |
| Volume and brightness | Replaces the centre with a speaker or sun (em = 0.40 h) while adjusting, holding for 1500 ms and cross-fading with Approach 12/s |

Icon style places network, volume and battery side by side as three icons using the same pitch as app icons; the battery has a 1.8 aspect ratio with a Faint outline and Text charge fill and bolt.

#### Visualiser Bars

The five bars shown on the taskbar, menu bar and Now Playing card during playback:

| Location | Specification |
| --- | --- |
| Taskbar | Inside a square 80% of the icon square; bar width = side × 0.11, gap × 0.0925 |
| Menu bar | 14 × 14, bar width 1.75 |
| Now Playing card | Width 20, bar width and gap equal width / 9 |

The five bars have envelope weights 0.58, 0.86, 1, 0.80 and 0.52, resting at 22% height (plus 18% × weight while paused). Heights follow audio level—rising at 26/s and falling at 18/s—with independent rhythms; bars take the artwork's dominant colour when present, or Text otherwise.

#### Minimise

When enabled, a minimising window flows into its taskbar icon like a liquid drawn into a bottle: the neck narrows to 70% of the icon width, both lateral pinch and axial pull use smoothstep, and the final 14% fades out. Four speed tiers (fly in / absorb): Fastest 280 / 95 ms, Fast 400 / 125 ms, Standard 560 / 160 ms (default), Slow 760 / 200 ms. Restoring plays the same motion in reverse and can turn back mid-flight.

#### Moonrise Buoy

While the taskbar is hidden, an app requesting attention rises like a buoy from a thin sea surface along the bottom edge of the screen:

| Phase | Specification |
| --- | --- |
| Sea surface | Matches the taskbar's width, depth max(48, icon + 24); waterline 6, five wave layers; fades over 40 at both ends; 450 ms fade in |
| Rise | 1100 ms, 40 icon rising from 24 below the water tilted by ±35°, throwing droplets and bubbles as it breaks the surface |
| Float | Settles on a 0.42 s, ζ 0.62 spring to a 5 draft, bobbing with the waves for 3200 ms |
| Leave | Sinks and fades out over 180 ms after leaving the screen; with "Stay visible" enabled, lingers half-submerged at 55% icon opacity until clicked |

The sea and splash use translucent white to pale blue layers (#F0F7FF to #FCFEFF) with white highlights. Three quality tiers: Balanced (default, 60 fps), Best (finer sampling and more particles) and Effects off (30 fps, no highlights or splash). Clicking the buoy opens the app; summoning the taskbar dismisses the buoy.

#### Input Method Bubble

When switching input methods, a liquid-glass bubble emerges at the bottom centre of the screen showing the new input method glyph (Large Title), then bursts:

| Phase | Specification |
| --- | --- |
| Emerge | 360 ms: rises 18 from below with Ease Out, scales 0.5 → 1 (Ease Out Back), fades in over 220 ms |
| Float | 700 ms, drifting 10 upward with a subtle breath |
| Burst | Swells, then breaks into scattering droplets and fades out over 440 ms |

Bubble diameter is 64; rapid switches merge new smaller bubbles, growing the diameter logarithmically up to 102. Uses the popup glass and ink. Suppressed while the taskbar is visible (the glyph is already on the bar).

### 13 Popups

Popups sit 12 above the bar and stay within the workspace. The start menu aligns to the bar's left edge (or horizontally centred by option); tray, control centre, calendar and notifications align to the bar's right edge. Popup corner radius follows the bar.

#### Start Menu

| Part | Specification |
| --- | --- |
| Grid | Small 7 × 3, Medium 9 × 4 (default), Large 11 × 5, Extra large 13 × 6; cell 72 × 88, icon 40; outer margin 24 |
| Icon sizes | 32 / 40 / 48 / 64, corresponding to cells 64 × 80 / 72 × 88 / 96 × 104 / 112 × 112; labels Footnote (Body at 48, Headline at 64) |
| Bottom bar | A panel-width capsule 12 below the panel, height matching the bar; account on the left (32 avatar and user name), power, tray, battery, volume and network on the right (32 icon buttons, gap 4) |
| Power | A small glass pane expanding 8 inside the panel's bottom-right corner: width 176, row 44, padding 12; scales from 0.5 at the bottom-right corner on the Pop spring while tiles beneath fade out |
| Search row | 40 search field; "All apps" button on the right beside a 32 sync button |
| Resizing | Drag the arc grip at the top-right corner or choose from the context menu; scales from the bottom-left anchor on a spring (0.40 s, ζ 0.82) as icons glide to their new cells |
| All apps | Row 44, icon 24, letter heading 32; 24-wide letter index on the left, showing a 56 letter callout while scrubbing |
| Folders | 2 × 2 grid of 14 mini-icons on a 40 plate; opens into a separate pane of glass (3–4 columns, title row 56, padding 16, corner radius concentric with the panel) on a 0.46 s, ζ 0.72 spring; icons underneath blur and fade to 55% |
| Dragging | Icon scales to 1.08 following the pointer; after 220 ms dwell other icons make room, hovering over an icon merges into a folder, and dwelling 550 ms at either side turns the page |

#### Control Centre

| Part | Specification |
| --- | --- |
| Width | 336, two columns of 164, gap 8, module padding 12 |
| Modules | Top block 152 (Wi‑Fi and Bluetooth together; battery and casting 72 each); sliders and addable modules 72 |
| Leading column | 36 wide on the left of each module, centreline 30 from the module's left edge: round switches (36), battery ring (radius 15, stroke 4) and icons (24) all centre on it; text starts at 60 |
| Addable modules | Four slots per row, 78 each: a tile spans two slots, a wide tile spans four, and a round button sits in one slot (diameter 56 / 64 / 72, default 56) |
| Active state | Tiles and round buttons fill whole (85%) with white text and icons; airplane and Do Not Disturb use function colours, all others use Accent |
| Slider cards | Title row Body, track height 24, 12 from bottom |
| Sub-pages | Header 56, footer 44, section 32, list row 44, per-app volume row 56; switching between home and sub-pages takes 320 ms Ease Out as panes of glass merge into one |
| Wi‑Fi | Selecting a secured network expands a card below with the control library's password field and a "Connect" button; errors use an inline notice |
| Cast | One tile (height 72) for each of the four projection modes, illustrating two displays |

#### Calendar

Width 336, padding 16. Month row 48, weekday headers 24, date rows 44 each (date Headline, lunar date Caption), footer 44; month navigation buttons 32 × 32, gap 4.

#### Notifications

Width 384, card gap 8.

| Part | Specification |
| --- | --- |
| Card | 88 with an app icon (icon 36, inset 16 from left); 112 text-only (app name on a top line); corner radius min(panel radius, card height / 2) |
| Text | Title Body Semibold, body Body Subtext up to two lines, app name Footnote Semibold Subtext, timestamp Footnote Faint |
| Unread | Control library's dot (Accent) |
| Close | 24 Tinted icon button appearing at the top-right corner on hover |
| States | Scales to 1.008 on hover, 0.97 on press, with click ripple |

- **Pop-up.** Anchors 12 from the bar by default and may stack: two layers peek by 8, inset 12; scroll wheel flips through the stack. May also be placed in any screen corner, tiled without stacking.
- **Enter and exit.** New cards slide in 18 from the bar's direction (or from the screen edge in corner mode); exit takes 340 ms Ease Out, shifting 36 sideways and scaling down 7%. Holds for 6 s by default (3–30 s), pausing while hovered. Notifications from the same source with the same title merge counts within 120 s.
- **Notification centre.** Opened from the taskbar's bell: a 384 × 44 capsule sits beneath the card list, with the count or empty state on the left and "Clear all" and "Collapse" buttons on the right.
- New notifications hold off while Do Not Disturb, a full-screen app, or another panel is active.

#### Tray

Each icon cell 40, icon 20, divider 12; at most 6 columns, balancing row lengths (13 items lay out as 5, 5, 3), at least 4 columns, last row left-aligned. Padding follows panel radius as clamp(0.65 R, 14, 22). Icon tooltips use the control library's tooltip; an attention dot appears at the top-right corner when an app requests attention. A "System tray" entry sits along the bottom.

#### Window Preview

One card per window: title row 32 (16 app icon and Footnote title, with a 24 close button appearing on the right on hover) above a live window thumbnail (height 120, width 144–224 following window aspect ratio). Card padding 8, gap 8, corner radius 16, concentric with the panel. Appears after 450 ms hover with thumbnail fading in over 140 ms; dismisses 320 ms after leaving; switching to another app while a preview is open waits only 60 ms.

**Window peek.** Resting the pointer on a preview card for 300 ms shows that window in place while covering the rest of the screen with a scrim (light #F5F5F5, dark #141414, 62%, 180 ms fade in).

#### Now Playing

| Part | Specification |
| --- | --- |
| Panel | Width 336, padding 16, content type |
| Artwork | 56, corner radius 12; music icon placeholder when no artwork is available |
| Titles | Track Body Semibold, artist Body Subtext, starting 12 to the right of the artwork; visualiser bars at the top right |
| Progress | Control library's scrubber; timestamps at both ends in Caption Subtext, tabular, width 40 |
| Controls | Five icon buttons in one row, pitch 56: favourite (32), previous, play / pause, next (40), lyrics (32); favourited heart is Pink |
| Multiple players | "1/2" capsule at the top right; click to cycle |

The artwork's dominant colour (sampled from saturated, bright regions and lifted for legibility on glass) tints the visualiser bars and hovered progress.

#### Weather

Panel opened from the menu bar's weather entry: width 336, module padding 12.

| Part | Specification |
| --- | --- |
| Header | 56, city name Headline |
| Now | 84: temperature Hero, condition Body Semibold, high/low Footnote Subtext; 40 weather graphic on the right |
| Hourly | Section 32 + 72: six columns, time Footnote Subtext, temperature Body Semibold, 22 graphic |
| Forecast | Section 32 + 32 per day: weekday, 20 graphic, low, range bar (width 140, height 5, shared weekly scale), high |
| Footer | 44: "Open Weather" link |

Weather graphics and range bar colours match the weather widget (§16); today's bar marks the current temperature with a double-ring dot: #1C2333 55% outer ring and white centre on light glass, white outer ring and #1C2333 90% centre on dark glass.

#### Context Menu

The control library's menu: width 200–320, corner radius 20, padding 4, menu items 32-tall capsules.

#### File Stacks

Fan: icon 40, step 48, fanning along an arc of radius 1000 over 340 ms Ease Out Back(1.25) with a 22 ms stagger per item; collapses over 170 ms. Column: width 256, row 44, icon 24, padding 8, staggered entrance over 240 ms with a 14 ms stagger per item. Name capsule height 28, horizontal padding 12, 8 from the icon. Empty folders show an empty state with an "Open folder" button.

### 14 Stage Manager

Stage Manager uses no glass or backing plate; each window is a card. The strip has two modes: always visible (stays on the side, hiding when a window is maximised or fills the screen) and hover reveal (hidden at rest, sliding out when the pointer touches the screen edge).

| Part | Specification |
| --- | --- |
| Frame | 176 × 112, rotated 22° around the vertical axis (inner edge recessed, viewing distance 340), corner radius 8, shadow offset 6 downward |
| Stacking | At most 3 windows per group; each layer steps 9 inward, 8 upward and 26 back, scaling down 7% |
| App icons | 32, stacked in a column along the outer edge, 10 from the outer edge, flush with the front window's lower corner, at most 3 icons staggered by 24 |
| Arrangement | Frame spacing 36 (24 icon overhang + 12); 24 from the screen edge, vertically centred in the workspace minus the bar; at most 6 groups |
| Hover | Card rotates to ~7° and scales up 6% |

| Motion | Specification |
| --- | --- |
| Reorder | Spring 0.42 s, ζ 0.86 |
| Enter and leave | Critically damped spring 0.30 s; opacity 0 → 1, scale 0.9 → 1 |
| Slide out from edge | 380 ms cubic Ease Out, staggered 32 ms top to bottom, rotating from 56° to 22°; retract 210 ms |
| Window fly in / out | 460 ms; restores window at 86% on return, fading snapshot out over 150 ms after landing |

### 15 Launchpad and Spotlight

**Launchpad.** Roughly two-thirds of the workspace, within 680–960 × 480–656, 24 from the screen edge, corner radius at least 24; may also fill the screen (corner radius 0, optional 45% black scrim with ink fixed to light).

| Part | Specification |
| --- | --- |
| Grid | 7 × 5 with 64 icons when ≥ 1200 × 720; 6 × 4 with 56 icons when ≥ 900 × 540; 5 × 4 with 52 icons otherwise. Full-screen: 7 × 5, icons 64–104 |
| Search and categories | Search field 288 × 40, 32 from the top; a row of category chips 12 below using the control library's chip, starting with "All" and ending with a 32 plus button; scrolls horizontally when overflowing |
| Icon labels | Footnote, 8 below the icon; truncated names show a tooltip on hover |
| Folders | Expand in place, replacing the grid; folder icons show a 3 × 3 grid of mini-icons; titles rename in place |
| Dragging | Icon scales to 1.08 following the pointer while others make room at 16/s; hovering over an icon merges into a folder (drop target); dwelling 450 ms at either side turns the page |
| Multi-select | Entered when adding apps to a category: check boxes at the top-right corner of icons, "Cancel" (Tinted) on the left and "Done" (Accent) on the right of the header; folders show the selected count (Accent count badge) |
| Page dots | Diameter 8, pitch 16, 40 from the bottom |
| Motion | Open 300 ms Ease Out scaling 1.08 → 1; close 200 ms scaling to 1.05 and fading out; page turn spring 0.42 s, ζ 0.9; category switch 200 ms |

When loading the app list takes longer than 150 ms, the control library's spinner appears; empty categories show an empty state and an add tile.

**Spotlight.** Width 768 (at least 480 on narrow screens), positioned 14% of workspace height from the top, corner radius 24.

| Part | Specification |
| --- | --- |
| Input | Large field 56 using Title; three scope buttons on the right (Apps, Files, Settings), 32 round chips at pitch 36 |
| Results | Row 40, icon 24, row inset 8; maximum height 600, tracking content height at Approach 70/s |
| Sections | Header 24 (Footnote Semibold Subtext); a small "Show all" button appears on the right when items exceed the limit |
| Answers | Calculations and unit conversions: calculator icon, answer in Title Semibold followed by "= expression" in Body Subtext; when selected, "Enter to copy" appears on the right |
| Files | Hovered or selected rows show a trailing 24 icon button to reveal in File Explorer |
| Footer | 28: result count on the left, keyboard hints on the right (the control library's keyboard shortcut) |

Selected rows use Accent fill, and buttons inside them use the OnAccent style.

### 16 Widgets

#### Grid

Cell 160, gap 16, padding 16, corner radius 24. Small 160 × 160, Medium 336 × 160, Large 336 × 336 (Medium matches the width of right-hand panels). The left and right halves of the grid anchor to their respective screen edges with a 24 margin. On hover, arc grips appear at both lower corners (6 inside the corner radius, stroke 3.5, Subtext); dragging either side resizes while anchoring the opposite side.

#### Material

| Material | Specification |
| --- | --- |
| Glass | Matches the global material; ink switches with glass luminance |
| Dusk | 22% black overlay on glass, ink fixed to white, halo deepened to 50%; accents and charts use white at varying opacities |
| Colour | Opaque white face, soft outer shadow offset 2 downward, ink #1D1D1F, no halo; accents: red #FF3B30, orange #FF9500, green #34C759, blue #007AFF |

The Colour weather widget uses sky gradients: clear day #2F7BD6 → #63A9EA, clear night #0C1631 → #2A3E68; cloudy/fog, rain/snow and thunderstorms shift progressively greyer.

#### Content

- **Weather.** City Headline, primary temperature Hero, condition Body, high/low Footnote (Body on Medium); Medium adds 6 hourly columns (time Footnote, temperature Body); Large adds a 5-day forecast (Body) whose daily range bars share a weekly scale running cold to warm (−5 °C #5AC8FA, 8 °C #63E6BE, 18 °C #FFD60A, 28 °C #FF9F0A, 36 °C #FF453A), with a double-ring dot marking the current temperature on today's bar as in the weather panel. Weather graphics are coloured: sun and bolt #FFD60A, rain #64D2FF; with light ink, crescent #F2F2F7, cloud #F7F8FA and storm cloud #D1D5DB; with dark ink, crescent #F5C451, cloud #A4ADB8 and storm cloud #7D8794.
- **Network.** One row each for download and upload: rate arrow, tabular value and smaller unit aligned on one baseline; values use Title / Headline on Small and Large Title / Title on Medium. The sparkline covers one minute with the newest second on the right edge; download blue #0A84FF, upload orange #FF9F0A. The vertical axis rounds peak speed up to 1, 2 or 5 × 10ⁿ, with a floor of 16 KB/s.
- **Bluetooth devices.** Lists only connected devices reporting battery level, up to 4. Small shows 2 × 2 rings (radius 21) enclosing each device icon; Medium shows four rows. 20% and below is red; all else is green.

Other widgets:

| Widget | Sizes | Contents |
| --- | --- | --- |
| Clock | Small, Medium | Small: one dial (numerals 1–12, orange second hand); Medium: four city dials, dark face at night |
| Digital clock | Small, Medium | City, time (Hero), weekday (Accent) and date; Medium adds three cities on the right |
| Calendar | Small, Medium, Large | Small: weekday, day (Hero), lunar date; Medium adds a compact month grid; Large: full month with Body solar dates, Caption lunar dates and Accent for today |
| Battery | Small | Ring (radius 44) with device icon inside and charge level below (Title) |
| System | Small, Medium | CPU, GPU and memory: three progress bars on Small, three rings on Medium; Orange above 70%, Red above 90%, Green otherwise |
| Notes | Small, Medium, Large | Orange title, Body text, editable in place |
| Reminders | Small, Medium, Large | Title and remaining count (Orange), each item a check box and label; completed items use Subtext with strikethrough; add at the end |
| Photos | Small, Medium, Large | Full-bleed photo, cycling every 10 minutes |
| Music | Small, Medium | Artwork, visualiser bars, titles and controls matching the Now Playing card; Medium adds a scrubber |
| Desktop files | Medium, Large | Five columns of file icons (Medium 32, Large 40), Caption labels; Large adds five compact filter chips along the top; add tile at the end |
| Desktop apps | Small, Medium, Large | Small: 3 × 3 grid of 36 icons without labels; Medium and Large: four columns of 40 / 48 icons; add tile at the end |

When no data is available (no network, no devices, no photos), widgets show the control library's empty state. Rings and progress bars use the control library's ring and progress bar; buttons, check boxes and scrollbars inside widgets all come from the control library.

### 17 Settings

Settings is Atrium's only regular window: a fixed top bar above three columns—navigation, workspace and inspector.

#### Window

| Part | Specification |
| --- | --- |
| Window | Default 1440 × 920 (not exceeding 92% of workspace), minimum 980 × 680; Mica sidebar, light grey workspace (light #F5F5F7, dark #1C1C1E) |
| Top bar | Height 56; 24 product icon and name (Headline) on the left; save actions on the right. The page title sits at the top of the page (Large Title) and scrolls with the content |
| Sidebar | Width 256; 40-tall search field at the top; navigation grouped into Appearance, Features, Modules and General, each with a section header; each item height 40, corner radius 20, 20 icon box; selected item is an accent capsule with white text. At the bottom sit the update button, Atrium's running status (status dot) and master switch, beneath a 36 fade |
| Workspace | Maximum width 1120 (Design language page 1280), horizontal padding 32, top padding 24, bottom padding 160 (leaving room for the taskbar); opens with a live preview (height 520, or sizing to content), followed by the page's primary choices; page switches fade in over 240 ms while rising 10 |
| Inspector | Width 320, padding 24, 1-wide left divider; parameters are grouped by category with "Restore defaults" on the right of each group heading. Collapses below the workspace when the workspace narrows below 900 |
| Unsaved changes | Top bar right shows a status dot (Orange), "Unsaved", "Revert" and "Save"; after saving, the status dot turns Green and "Saved" appears for 1.6 s; 160 ms opacity transition |
| Feedback | Action outcomes use the control library's banner at the top of the workspace; confirmations use a dialog |

#### Controls

| Control | Specification |
| --- | --- |
| Button | Height 32, capsule, Body, horizontal padding 12 (primary button 16); "Restore defaults" height 24, Footnote |
| Switch | 44 × 24, knob 20 (inset 2), Accent when on. On press, the knob stretches 1.26× towards its destination and compresses vertically to 0.93 (150 ms); on release, it recovers on a bouncy spring (ζ 0.52) while sliding across over 0.36 s with subtle overshoot |
| Slider | Track 4, knob 20 (white, hairline stroke); value right-aligned with unit |
| Segmented control | Track height 32, corner radius 16; selected segment is a white capsule with a 1-wide accent stroke (height 28, corner radius 14, concentric) that slides and resizes (Approach 16/s); unselected segments use Subtext |
| Dropdowns and menus | The control library's menu: trigger and options are 32-tall capsules; popup corner radius 20, stroke 1 + padding 3, concentric with the options |
| Buttons in cards | Where buttons sit near a card's corner, the card follows the nesting rule: corner radius 24, stroke 1 + padding 7, the buttons and blocks in its corners R16 |
| Parameter card | White fill, 1-wide stroke, corner radius 24, padding 16, gap 12; contains only a title-and-value row and a slider row |
| Group card | The control library's grouped list: corner radius 24, row height 56, horizontal padding 16, row dividers aligned with text; empty lists show an empty state |
| Scrollbar | The control library's scrollbar: a 4-wide capsule, 6 when hovered, visible only while scrolling |

Settings and the native interface share one definition of every control ([control library](CONTROLS_EN.md)). Supplementary notes for individual options live in tooltips and never occupy row space; notes affecting a whole group or needing to be seen beforehand sit below the group in Footnote Subtext.

---

## Quality

### 18 Performance

- At 60 Hz a frame budget is 16.7 ms. Popup rendering takes at most 4 ms per frame; consecutive frames during animation stay within 20 ms.
- Bars, glass and popups render independently: popup updates do not redraw the bar; unchanged backgrounds do not redraw glass.
- Motion is frame-rate independent: dropped frames never slow an element down, only skip intermediate frames.
- Runs smoothly on integrated graphics, 4 GB RAM and 60 Hz displays: popups render on the CPU and release on close; widgets may switch to a static wallpaper backdrop that recomposites only when the wallpaper changes.

### 19 Checklist

- [ ] Dimensions come from this specification or can be written as a derived formula.
- [ ] Spacing is on the spacing scale; other independent dimensions sit on the 4 DIP grid.
- [ ] Type sizes come from the type scale, with at most three sizes per surface.
- [ ] Controls come from the control library ([CONTROLS_EN.md](CONTROLS_EN.md)); interface code never draws a control itself.
- [ ] Icons come from the icon set in one of the five icon box sizes.
- [ ] Row heights and panel padding match their panel type.
- [ ] Corner radii come from the radius scale or the nesting rule; capsule controls use height / 2.
- [ ] Opacities come only from the ink table.
- [ ] Interactive states follow §9; shadows use the elevation heights in §5.
- [ ] Translation and scaling use springs or Ease Out and are interruptible; exits are shorter than entrances and do not bounce.
- [ ] Primary hit targets are at least 40 × 40.
- [ ] Checked over both light and dark wallpapers: ink switches cleanly and text remains legible.
- [ ] Previews in Settings use the exact same values as the live interface.

---

## Appendix A · Implementation

**Tokens.** Grid, spacing, type sizes, weights, corner radii, icon boxes, row heights, hit targets, ink values, colours, solid surfaces, control sizes and menu bar metrics live in [`design-tokens.json`](design-tokens.json). `tools/generate-design-tokens.py` generates native `design_tokens.h` (`atrium::design::k…`), Settings `DesignTokens.cs` (`Design.…`) and `DesignColors.xaml` (brushes for solid surfaces, accent and function colours). Motion curves live in `native/core/motion.h`. When changing a value, update the JSON, regenerate the files, and update this document together.

**Icon set.** Masters live in `assets/icons/*.svg`, based on Tabler Icons (MIT; licence in `assets/icons/LICENSE`), with modified or custom masters noted at the top of each file. `tools/generate-icons.py` compiles them into path data containing only move, line, cubic Bézier and close operations, generating `native/core/render/icon_data.h` (`Icon::…`) and `IconData.cs` (`Icon.…`). Both sides reference icons by name via `Canvas::Icon` / `DrawIcon` and `Icons.Create` / `IconView`. Rate arrows use `Canvas::Arrow` / `ArrowGlyph`.

**Control library.** Controls are defined in [CONTROLS_EN.md](CONTROLS_EN.md); the native implementation is `native/core/ui/kit.h` (`kit::`), Settings uses the styles in `ContinuousControlParts.xaml` and friends plus building blocks such as `MenuRowStyle`, `IconView` and `SceneKit`. Control sizes live under `control` in `design-tokens.json`.

**Continuous curvature.** Native `corner_profile.h`, shader `glass.hlsl` and Settings `CornerProfile.cs` share one equation and one parameter set.

**Exceptions.** Native startup-error boxes and file-picker dialogs use Windows system dialogs. The colour picker in Settings uses WinUI's ColorPicker (housed inside the control library's menu frame), and the derived accent shades (`SystemAccentColorLight1–3`, `Dark1–3`) are required by WinUI templates. Internal symbols inside stock WinUI control templates in Settings (checkbox checkmarks, text box clear buttons, scrollbar arrows) are drawn by the system; templates overridden by Atrium use the icon set. Elements modified by visual states inside a WinUI control template cannot attach implicit transitions; place transitions on elements outside the template or use a Storyboard.

**Related documents.** Tray data sources, matching and click dispatch are documented in [TRAY.md](TRAY.md).

## Appendix B · References

- Apple Human Interface Guidelines: [Typography](https://developer.apple.com/design/human-interface-guidelines/typography), [Layout](https://developer.apple.com/design/human-interface-guidelines/layout), [Motion](https://developer.apple.com/design/human-interface-guidelines/motion), [Materials](https://developer.apple.com/design/human-interface-guidelines/materials), [SF Symbols](https://developer.apple.com/design/human-interface-guidelines/sf-symbols)
- WWDC23 [Animate with springs](https://developer.apple.com/videos/play/wwdc2023/10158/); WWDC18 [Designing Fluid Interfaces](https://developer.apple.com/videos/play/wwdc2018/803/)
- Microsoft Fluent 2: [Layout](https://fluent2.microsoft.design/layout), [Motion](https://fluent2.microsoft.design/motion), [Iconography](https://fluent2.microsoft.design/iconography)
- Material Design 3: [Layout](https://m3.material.io/foundations/layout/understanding-layout/overview), [Icons](https://m3.material.io/styles/icons/designing-icons), [Easing and duration](https://m3.material.io/styles/motion/easing-and-duration)
- Figma: [Corner smoothing](https://help.figma.com/hc/en-us/articles/360050986854-Adjust-corner-radius-and-smoothing)
- [WCAG 2.2](https://www.w3.org/TR/WCAG22/): 1.4.3 Contrast (Minimum), 2.5.8 Target Size (Minimum)
