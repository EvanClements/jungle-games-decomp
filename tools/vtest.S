# vtest.S -- DOS-mode smoke test for the engine's VESA 640x480x256 path.
#
# Builds a 16-bit .COM that
#   1. sets VESA mode 0x101 (640x480x256),
#   2. programs the DAC with a known ramp (R = i, G = i, B = 0 for the low
#      64 entries, so every index is visible),
#   3. bank-switches to 0 and fills the whole 64 KB window with a rolling
#      0..255 pattern.
# A correct capture therefore shows ~103 rows of pattern (640x480x8bpp: the
# 64 KB window is 102.4 rows) and 64+ distinct colours. Anything else means
# the *engine* cannot render this mode, not that a Windows display driver is
# failing to draw -- see findings/oracle.md.
#
#   as --32 -o /tmp/vtest.o tools/vtest.S
#   ld -m elf_i386 -Ttext 0x100 --oformat binary -o VTEST.COM /tmp/vtest.o
#
# `tools/oracle.sh smoke` does exactly that and checks the captured frame.

.code16
.text
.globl _start
_start:
    # VESA 0x101 = 640x480x256 via INT 10h AX=4F02h
    movw $0x4F02, %ax
    movw $0x0101, %bx
    int  $0x10

    # DAC ramp: entry i = (i & 63, (i >> 2) & 63, 0), written through the
    # standard 0x3C8/0x3C9 path (index register first).
    movw $0x3C8, %dx
    xorb %al, %al
    outb %al, %dx
    movw $0x3C9, %dx
    xorl %ebx, %ebx
1:  movb %bl, %al
    andb $63, %al
    outb %al, %dx               # R
    movb %bl, %al
    shrb $2, %al
    outb %al, %dx               # G
    xorl %eax, %eax
    outb %al, %dx               # B
    incb %bl
    jnz  1b

    # VESA 4F05h: display window = bank 0
    movw $0x4F05, %ax
    xorw %bx, %bx
    xorw %dx, %dx
    int  $0x10

    # fill the 64 KB window with 0..255, wrapping
    movw $0xA000, %ax
    movw %ax, %es
    xorw %di, %di
2:  movb %bl, %al
    movb %al, %es:(%di)
    incb %bl
    incw %di
    orw  %di, %di
    jnz  2b

    # park here; the harness captures the frame, then stops the instance
3:  jmp 3b
