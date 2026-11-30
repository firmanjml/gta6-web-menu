/* Files embedded in the executable. Paths are relative to the project root (the Makefile passes -I.). */
    .section .rodata

    .macro asset name, file
    .global asset_\name
    .global asset_\name\()_end
    .balign 16
asset_\name:
    .incbin "\file"
asset_\name\()_end:
    .byte 0
    .endm

    asset defs_main,    "defs/gta6_ppsa38500_0100.json"
    asset defs_spawner, "defs/vehicle_spawner.json"
    asset defs_extras,  "defs/extras.json"
    asset defs_player_actions, "defs/player_actions.json"
    asset defs_weapons, "defs/weapons.json"
    asset defs_peds,    "defs/ped_spawner.json"
    asset index_html,   "web/index.html"
    asset app_js,       "web/app.js"
    asset style_css,    "web/style.css"
    asset manifest,     "web/manifest.webmanifest"
    asset sw_js,        "web/sw.js"
    asset icon_svg,     "web/icon.svg"
    asset icon_192,     "web/icon-192.png"
    asset icon_512,     "web/icon-512.png"

#if defined(__linux__) && defined(__ELF__)
    .section .note.GNU-stack,"",%progbits
#endif
