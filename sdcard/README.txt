espos - SD card staging area
============================

Mirrors what should live on the microSD card. NOT part of the firmware build
(PlatformIO only compiles src/ /include/ /lib/). Copy the contents onto a
FAT32-formatted card - anywhere on it, in folders or not, your choice.

How the apps see the card
-------------------------
  NOTES  - walks the whole card, lists every text file  (.txt .md .csv ...)
  BOOKS  - walks the whole card, lists every e-book file (.epub .pdf .mobi ...)
  MEDIA  - (later) whole card, audio/video/image files
  FILES  - a real browser: every file and folder from the root, tap a folder
           to go in, breadcrumb / back to come out

So you dump files wherever is convenient; each app filters by type. The
folder layout on the card is only for your own organisation.

Serial log on boot: "sd: mounted ..." or "sd: no card ...". The status-bar
SD icon is dim when no card is present.

Sort
----
Bottom-bar "Sort: Name / Recent" toggle per app (persisted). Recent = file
modification time, newest first. The mock .txt files here have distinct
mtimes so the two orders differ - only if the copy preserved timestamps.
