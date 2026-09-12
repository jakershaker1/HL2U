# Embeds the PEG grammar file as a C++ raw string literal in grammar.h,
# with one fix applied on the way through.
#
# ---------------------------------------------------------------------------
# The Comment rule fix
#
# decaf's grammar captures a comment's text *without* its leading ';':
#
#     Comment <- ';' [ \t]* <(!EndOfLine .)*> _
#
# and `assembleClauses` pushes that capture (`node->token`) into
# `shader.comments`. But the consumer of those strings, `parseComment` in
# gfd.cpp, matches them against a regex that starts with a literal ';':
#
#     ";[[:space:]]*\\$([_[:alnum:]]+)..."
#
# using `std::regex_match`, which must match the *whole* string. A token like
#     $MODE = "UniformRegister"
# therefore never matches, `parseComment` returns false, and the caller does
# `continue`.
#
# The effect is that **every `$` metadata directive is silently ignored**. Not
# some of them, and with no diagnostic: the shader still assembles, and the
# .gsh comes out with all its registers left at the values the tool derives
# itself. In practice that means `NUM_SQ_VTX_SEMANTIC = 0` and an empty
# ATTRIB_VARS array, so the vertex shader consumes no attributes at all and
# draws nothing, while the file looks superficially fine. It cost a full
# build-and-run cycle to find, which is why this note is this long.
#
# Moving the token boundary to include the ';' makes the capture what
# parseComment expects. Fixing it here rather than in the decaf checkout keeps
# it from being lost the next time build.sh re-clones.
# ---------------------------------------------------------------------------

file(READ "${IN}" CONTENTS)

set(COMMENT_RULE_BROKEN "Comment <- ';' [ \\t]* <(!EndOfLine .)*> _")
set(COMMENT_RULE_FIXED  "Comment <- <';' [ \\t]* (!EndOfLine .)*> _")

string(FIND "${CONTENTS}" "${COMMENT_RULE_BROKEN}" COMMENT_RULE_POS)
if(COMMENT_RULE_POS EQUAL -1)
    # Fail loudly rather than emitting a grammar that silently drops metadata.
    # If decaf reworked the rule, re-check whether the mismatch above still
    # exists before deleting this.
    message(FATAL_ERROR
        "gen_grammar.cmake: expected Comment rule not found in ${IN}.\n"
        "  looked for: ${COMMENT_RULE_BROKEN}\n"
        "The upstream grammar changed. See the note in this file - without the "
        "fix, every '$' shader metadata directive is silently ignored.")
endif()

string(REPLACE "${COMMENT_RULE_BROKEN}" "${COMMENT_RULE_FIXED}" CONTENTS "${CONTENTS}")

file(WRITE "${OUT}" "const char *LatteGrammar = R\"(\n")
file(APPEND "${OUT}" "${CONTENTS}")
file(APPEND "${OUT}" ")\";\n")
