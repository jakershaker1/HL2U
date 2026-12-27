# espresso_stwcx.s - Espresso erratum: every stwcx. needs a dcbst of the same
# address right before it (the cores' snooping can otherwise let a
# store-conditional go wrong). coreinit's OS*Atomic functions do that; GCC has
# no Espresso target and its __sync_*/__atomic_* builtins do not.
#
# Not a source file of its own: CMakeLists.txt passes it to the assembler ahead
# of every compiled file (-Wa,<this file>), where this macro replaces the
# instruction. tools/check_stwcx.py checks the linked image.
	.macro	stwcx. rs, ra, rb
	dcbst	\ra, \rb
	.long	(31 << 26) | ((\rs) << 21) | ((\ra) << 16) | ((\rb) << 11) | (150 << 1) | 1
	.endm
