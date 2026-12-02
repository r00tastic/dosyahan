# Dosyahan UI competition — shared brief

Build one self-contained HTML prototype for the Dosyahan interface. This is a design competition: four agents get the same product and interaction brief, each with a different art direction. The main agent will render, review and score all four.

## Product

Dosyahan is a browser-based file manager for jailbroken PS5 consoles. It runs a single payload, serves a UI on port 6006, and manages internal storage, USB NTFS drives, archives, PKG installs and payloads. The UI is used from the PS5 browser on a TV with a DualSense controller, and from a desktop browser. Version 1.0.0, firmware 13.60.

## Required screen and behavior

Full-screen desktop UI, responsive down to 1000×700. Use `100vw`/`100vh`; do not lock to a fixed 1200×900 canvas. Use CSS `clamp()` for fluid type and spacing.

One left vertical navigation with six sections:

- Overview
- Files
- Transfers
- Storage
- System
- Settings

Requirements:
- Clicking a nav item switches the main content. Each section must have real content, not an empty placeholder.
- Controller-friendly: at least 44px nav rows, visible active and focus states, Up/Down moves focus, Enter selects, Escape returns to Overview. Show a controller hint (`D-pad ↑↓`, `X select`, `O back`).
- No horizontal-only primary navigation. No tiny targets. No hover-only affordances.

## Overview content

- A stylized PS5 console and one connected USB storage device (SSD, HDD or USB flash).
- An animated cable/data flow between the PS5 and the device. It should feel alive while transfers are active, and go idle when there are none.
- A preview control to switch the device illustration between SSD / HDD / USB so the three states can be judged. Label it clearly as a preview; the real app detects the device automatically.
- Detected device summary: name, capacity, free space, filesystem (NTFS or exFAT), read/write state.
- Two active transfers with speed/ETA, and a visible status line.

## Other sections

Keep them concise but functional:
- Files: a file list with a working search field.
- Transfers: two progress rows with Pause/Resume and Cancel; update the flow state.
- Storage: volume details, mount point, filesystem, read/write state, diagnostics.
- System: console/firmware/payload/port and a short log list.
- Settings: a few working toggles and read-only values.

## Technical constraints

- Single file. Inline CSS and JS. No build step.
- No external libraries, fonts, images, icon packs or network requests. System font stacks only.
- Inline SVG icons; no emoji as UI icons.
- No app code changes. Write only your assigned HTML file.
- Use realistic data for a 4 TB USB SSD (or the chosen device type), 825 GB internal storage, two transfers.
- Respect `prefers-reduced-motion`; animations must not be required to understand the UI.
- Text contrast at least 4.5:1. Visible focus rings. Semantic buttons. No horizontal overflow.

## Evaluation

The main agent will score:
1. Visual identity and originality (does it feel designed for this product, not a template?)
2. Controller usability and navigation logic
3. Information hierarchy and readability
4. Craft: typography, spacing, states, motion, contrast
5. Completeness of the six sections and interactions

Avoid generic AI palettes (especially pink/purple gradients, glassmorphism pills, random neon). The art direction must be deliberate and subject-specific.
