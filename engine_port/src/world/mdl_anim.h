//=============================================================================
// mdl_anim.h - posing a skeleton from a Half-Life 2 animation.
//
// What this is: a way to make a character stand in a real pose and play its
// idle. What it is NOT: an animation system with blending or runtime sequence
// choice - AccumulatePose always runs at weight 1.0, one sequence per model,
// chosen once by name at load.
//
// (Was, through docs/WORLD.md 9.10.11.3: one frame decoded once at load and
// baked into the model's bones, nothing decoded per frame. Since 9.15,
// AdvancePoses below decodes every posed model's idle again each frame -
// InitPose + AccumulatePose + Studio_BuildMatrices - into the model's shared
// m_PosedToModel. Since 9.15.2 (commit e07ba00), BuildInstancePose below
// decodes again, once per drawn instance, at the shared cycle plus a
// per-instance phase offset, into a scratch array that is never written back
// to the shared model - so two copies of one model do not move in lockstep,
// without a per-entity animation state to keep it in.)
//
// That is the right scope for what the port is missing. A citizen's reference
// pose is a T-shape facing an arbitrary direction, because nothing ever
// displays a reference pose in the real engine - it is the ANIMATION's root
// bone that turns a character to face their entity yaw. See docs/WORLD.md
// section 9.9.6.
//
// Four file layers stand between a model and one frame of animation, and every
// one of them is a place to be subtly wrong:
//
//   1. The character MDL carries one local animation, "@ragdoll", and a list
//      of $includemodel paths. Everything useful is in those.
//   2. The include MDL carries the sequences and animation descriptions - and
//      its own skeleton, which is NOT the same size as the character's.
//      female_07 has 72 bones; female_shared has 56. Bones are matched by
//      name; the 16 left over are procedural helpers driven by rules rather
//      than by animation data.
//   3. The frame data is in an external .ani file, addressed through an
//      animation block table in the include MDL. Not one shipped animation in
//      the human set is stored in the MDL itself.
//   4. Long animations are sectioned, and the section overrides the animation
//      description's own block and offset. Frame 0 is in section 0.
//
// The decoder was written and validated on the host first
// (scratchpad/anim_probe.py) precisely because of that. A wrong guess costs a
// second there and a three-minute emulator cycle here.
//
// See docs/WORLD.md section 9.11.
//=============================================================================

#ifndef HL2U_WORLD_MDL_ANIM_H
#define HL2U_WORLD_MDL_ANIM_H

class IFileSystem;
struct matrix3x4_t;

namespace world
{

class CStudioModel;

//-----------------------------------------------------------------------------
// Pose every loaded skeletal model in a standing idle, and bake it.
//
// Call after all models are loaded and before the static meshes are built -
// the pose changes no vertex data, but it does change what the bone matrices
// mean, and doing it before anything draws keeps that one-way.
//
// A model that resolves no usable sequence keeps its bind pose and says so.
// That is a supported outcome, not a failure: the model still draws.
//-----------------------------------------------------------------------------
void ApplyIdlePose( IFileSystem *pFileSystem );

//-----------------------------------------------------------------------------
// Posing off - every skeleton keeps its bind pose. Set by "nopose".
//
// The third leg of the A/B, and the one that separates the two halves of this
// feature. "noskin" says whether the bone path changes the picture at all;
// this says whether MOVING the bones does. A fault in the animation decoder
// and a fault in the skinning look the same without it.
//-----------------------------------------------------------------------------
void SetPoseEnabled( bool bEnabled );

//-----------------------------------------------------------------------------
// Whether the idle plays or stands still at cycle 0.
//
// Off is the reference half of an A/B: the pose at cycle 0 is what every
// earlier build produced, so a frame with this off should look exactly like
// one from before animation existed.
//-----------------------------------------------------------------------------
void SetAnimateEnabled( bool bEnabled );

// Dump the decoded cycle-0 skeleton of the first posed model, once, so it can
// be diffed against a host-side decode of the same animation. Diagnostic:
// `dumppose` in hl2u_map.txt.
void SetDumpPose( bool bEnabled );

//-----------------------------------------------------------------------------
// Step every posed model's idle and rebuild its bone matrices. Call once per
// frame, before anything draws, with a wall clock in seconds.
//-----------------------------------------------------------------------------
void AdvancePoses( double flCurrentTime );

//-----------------------------------------------------------------------------
// The pose of ONE instance of an animated model, at the model's shared cycle
// plus flPhaseOffset (0..1), so that two copies of the same model do not
// breathe in lockstep.
//
// Returns model-space bone matrices for every bone of pModel, in the same
// layout as CStudioModel::m_Bones[b].m_PosedToModel, or NULL when the model's
// shared pose is the right answer: not animated (no idle, or a one-frame one
// with no duration), posing off (`nopose`) or animation frozen (`noanim` -
// which must keep drawing exactly cycle 0 to stay the reference half of the
// animation A/B).
//
// Writes nothing into the model. The shared m_PosedToModel stays the unphased
// pose AdvancePoses built, because AdvancePoses measures its per-frame bone
// step against it - a phased pose left there would read as a bone jumping.
// The returned array is scratch, valid until the next call.
//-----------------------------------------------------------------------------
const matrix3x4_t *BuildInstancePose( const CStudioModel *pModel,
                                      float flPhaseOffset );

//-----------------------------------------------------------------------------
// One line: whether animation is running, over how many models, and what it
// costs. The cost is the question - this is per-model bone decode every frame.
//-----------------------------------------------------------------------------
void ReportAnimation();

//-----------------------------------------------------------------------------
// What happened: how many models were posed, with which sequence, and how many
// of each skeleton's bones the animation actually reached.
//-----------------------------------------------------------------------------
void ReportPoses();

} // namespace world

#endif // HL2U_WORLD_MDL_ANIM_H
