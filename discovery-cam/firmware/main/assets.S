    .section .rodata.assets, "a"
    .balign 16
    .global assets_start
assets_start:
    .incbin ASSETS_FILE
    .global assets_end
assets_end:
