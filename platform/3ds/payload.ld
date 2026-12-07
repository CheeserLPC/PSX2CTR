/*
 * Linker script for PSX2CTR relocatable .p2c payloads (game.p2c and hooks.p2c).
 * Linked with: -nostartfiles -nostdlib -Wl,-T,payload.ld -Wl,-q -Wl,--gc-sections -Wl,-e,ps1_game_module
 *
 * Three loadable segments:
 *   0: .text   (RX at runtime)
 *   1: .rodata (R  at runtime; starts with pinned Ps1GameModule)
 *   2: .data + .bss contiguous (RW at runtime)
 */

OUTPUT_FORMAT("elf32-littlearm", "elf32-bigarm", "elf32-littlearm")
OUTPUT_ARCH(arm)
ENTRY(ps1_game_module)

SECTIONS
{
    . = 0x00000000;

    .text ALIGN(0x1000) :
    {
        __p2c_text_start = .;
        *(.text.p2c_stubs)
        *(.text.p2c_stubs.*)
        *(.text)
        *(.text.*)
        *(.glue_7)
        *(.glue_7t)
        *(.gnu.linkonce.t*)
        . = ALIGN(4);
        __p2c_text_end = .;
    }

    . = ALIGN(0x1000);

    .rodata :
    {
        __p2c_rodata_start = .;
        KEEP(*(.rodata.p2c_module))
        *(.rodata)
        *(.rodata.*)
        *(.gnu.linkonce.r*)
        . = ALIGN(4);
        __p2c_rodata_end = .;
    }

    . = ALIGN(0x1000);

    .data :
    {
        __p2c_data_start = .;
        *(.data)
        *(.data.*)
        *(.gnu.linkonce.d*)
        . = ALIGN(4);
        __p2c_data_end = .;
    }

    .bss ALIGN(4) :
    {
        __p2c_bss_start = .;
        *(.dynbss)
        *(.bss)
        *(.bss.*)
        *(.gnu.linkonce.b*)
        *(COMMON)
        . = ALIGN(4);
        __p2c_bss_end = .;
    }

    .tdata : { *(.tdata .tdata.*) }
    .tbss  : { *(.tbss .tbss.* .tcommon) }
    .init_array : { *(.init_array .init_array.* .preinit_array .preinit_array.*) }
    .ctors : { *(.ctors .ctors.*) }

    /DISCARD/ :
    {
        *(.ARM.exidx*)
        *(.ARM.extab*)
        *(.eh_frame*)
        *(.comment)
        *(.note*)
        *(.fini_array*)
        *(.dtors*)
    }

    ASSERT(SIZEOF(.tdata) + SIZEOF(.tbss) == 0, "ERROR: .p2c payload must not use TLS (.tdata/.tbss)")
    ASSERT(SIZEOF(.init_array) + SIZEOF(.ctors) == 0, "ERROR: .p2c payload must not have static constructors (.init_array/.ctors)")
}
