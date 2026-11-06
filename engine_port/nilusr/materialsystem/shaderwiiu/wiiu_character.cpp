//=============================================================================
// Character face materials - eyes, teeth, and the fallback chains they carry.
//
// Purpose:
//   Every unregistered shader in every map tested is a piece of a face. A
//   per-map census (tools/map_shader_census.py) over the four maps the port
//   loads found exactly five shaders it does not provide:
//
//       eyes         24 materials   4 of 4 maps
//       eyeball      20 materials   4 of 4 maps
//       teeth        11 materials   4 of 4 maps
//       eyerefract    8 materials   2 of 4 maps
//       refract       1 material    1 of 4 maps
//
//   63 of those 64 materials are on character heads. There is no sixth thing.
//
// Why this is not a cosmetic problem:
//   A material naming an unregistered shader is NOT a missing material. It
//   resolves, and it answers IsErrorMaterial() with false - only the *shader*
//   is substituted, with shader_error, which sets no render state at all. No
//   depth test, no depth write, no culling, no blend. Whatever the previous
//   draw left in those registers is what the eye draws with.
//
//   So a citizen's eyes and teeth were being drawn with undefined depth and
//   culling: visible through the back of the head, z-fighting the face, or
//   vanishing, depending entirely on what was drawn immediately before. That
//   is a much better match for "some models are being corrupted" than a
//   missing texture would be, because the symptom moves with draw order.
//
// What these fallbacks do and do not buy:
//   They buy correct render state, which is the actual bug. They do not buy
//   the shaders themselves.
//
//   The real Eyes shader composites a separate $iris texture onto the sclera
//   at coordinates derived from where the eye is looking. VertexLitGeneric
//   draws $basetexture and stops, so an eye comes out as its sclera alone -
//   present, lit, correctly occluded, and without a visible iris. That is a
//   known and deliberate loss, recorded here rather than discovered later:
//   doing it properly needs per-eye look direction, which needs a posed
//   skeleton, which the port does not have yet. See docs/WORLD.md section 9.9.
//   [HL2U R20-E: superseded. Eyes and Teeth are real shaders now, in
//   wiiu_eyes.cpp; only Eyeball and the Refract chain are still aliases here.]
//
//   Teeth is the closest of the four - the real shader is VertexLitGeneric
//   plus a forward-lighting term that darkens the inside of the mouth.
//   Eyeball takes only $basetexture, so its fallback is exact.
//
// The two chains that are not one-liners:
//
//   EyeRefract carries no $basetexture at the top level - its textures are
//   $Iris, $CorneaTexture and friends, none of which VertexLitGeneric reads.
//   Falling it straight back would produce an untextured white sphere. But the
//   VMT already ships the answer: an "Eyes_dx8" sub-block holding $basetexture
//   and $iris, written for exactly this situation. CMaterial::PrecacheVars
//   chains the VMT section named after whatever GetFallbackShader returns, so
//   naming Eyes_DX8 as the fallback pulls that block in, and Eyes_DX8 then
//   lands on VertexLitGeneric with a real base texture.
//
//   Refract works the same way one step further out. Its Refract_DX60 block
//   sets $fallbackmaterial, which makes the material system discard this VMT
//   and load a different one entirely - for the Combine shield, an
//   UnlitTwoTexture additive that the port already registers. Refract_DX60 is
//   still registered as a terminator, because a Refract material that ships no
//   such block would otherwise fall through to shader_error, which is the
//   state this file exists to eliminate.
//=============================================================================

#include "shaderlib/cshader.h"

// memdbgon must be the last include file in a .cpp file
#include "tier0/memdbgon.h"

//-----------------------------------------------------------------------------
// The face. $basetexture is the sclera; the iris it would be composited with
// is lost - see the header.
//-----------------------------------------------------------------------------
// HL2U (R20-E): Eyes and Teeth are real shaders now (wiiu_eyes.cpp); the
// header above describes the state before. Eyeball is a dead shader in Valve
// (fallback Wireframe) and stays a VertexLitGeneric.
DEFINE_FALLBACK_SHADER( Eyeball, VertexLitGenericWiiU )

//-----------------------------------------------------------------------------
// Named so the VMT's own "Eyes_dx8" block chains in and supplies the
// $basetexture that EyeRefract does not carry at the top level.
//-----------------------------------------------------------------------------
// HL2U (R20-E): Eyes_DX8 is defined in wiiu_eyes.cpp, as the real Eyes shader.
// HL2U (R20-E): EyeRefract is a real shader now (wiiu_eyerefract.cpp).

//-----------------------------------------------------------------------------
// Refraction needs a copy of the frame behind the surface, which this backend
// has no render-target path for. The content's own DX60 fallback is the route:
// Refract_DX60 blocks carry $fallbackmaterial and the material system follows
// it to a wholly different VMT. The registration below only catches the ones
// that do not.
//-----------------------------------------------------------------------------
DEFINE_FALLBACK_SHADER( Refract, Refract_DX60 )
DEFINE_FALLBACK_SHADER( Refract_DX60, UnlitGeneric )
