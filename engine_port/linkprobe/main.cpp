// Link probe for the full vendored engine + game DLLs.
//
// This target exists to FAIL. It is an empty main() linked --whole-archive
// against every vendored module HL2U_FULL_ENGINE builds plus every library
// the real hl2u executable links, in the same order. Nothing here calls
// anything; the whole-archive flags force every object of every archive onto
// the link line, so the linker's undefined-reference list is a measurement of
// exactly how much of the real engine's external surface this port does not
// yet provide.
//
// Do not add stubs here to make it link. The number it prints is the point.
// See docs/ENGINE_BRINGUP.md.
int main(int /*argc*/, char ** /*argv*/)
{
    return 0;
}
