/* tools/rwsky_port.py: P4 retail words without a P3 address yet. Each reads/writes a zero word and is logged once. */
#pragma once
volatile unsigned *hyb_p4_unmapped_word(unsigned p4_address);
#define R32_UNMAPPED(a) (*hyb_p4_unmapped_word(a))
#define R8_UNMAPPED(a) (*(volatile unsigned char *)hyb_p4_unmapped_word(a))
