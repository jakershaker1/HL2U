# Embeds the PEG grammar file as a C++ raw string literal in grammar.h.
file(READ "${IN}" CONTENTS)
file(WRITE "${OUT}" "const char *LatteGrammar = R\"(\n")
file(APPEND "${OUT}" "${CONTENTS}")
file(APPEND "${OUT}" ")\";\n")
