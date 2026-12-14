// Copyright (C) Ipion Software GmbH 1999-2000. All rights reserved.
// [ CK 2001 ]

#include <ivp_physics.hxx>
#include <ivp_compact_ledge.hxx>
#include <ivp_compact_surface.hxx>

void IVP_Compact_Surface::byte_swap()
{
/*

  IVP_U_Float_Point3	mass_center;
  IVP_U_Float_Point3	rotation_inertia;
  IVP_FLOAT		upper_limit_radius;
  unsigned int	max_factor_surface_deviation:8;
  int			byte_size:24;		// size of whole structure in bytes
  int			offset_ledgetree_root;	// offset to root node of internal ledgetree
  int			dummy[3];		// 16byte memory align
*/
	mass_center.byte_swap(); // 3 floats
	rotation_inertia.byte_swap(); // 3 floats
	ivp_byte_swap4( (uint&) upper_limit_radius ); // 1 float
	ivp_byte_swap4( (uint&) offset_ledgetree_root ); // 1 float
	
	uint bitfields = *(uint*)( &upper_limit_radius + 1 );	

#if defined (__POWERPC__)
	
#elif defined (WIN32)

	uint bitfield0 = bitfields << 24;
	uint bitfield1 = bitfields >> 8;
	bitfields = bitfield0 | bitfield1;

#endif

	ivp_byte_swap4( bitfields );

	//XXX COMPILER SPECIFIC XXX
	max_factor_surface_deviation = (uchar)( bitfields & 0x0FF);
	byte_size = (uint)(( bitfields & 0xFFFFFF00) >> 8);

	uchar sd = max_factor_surface_deviation;
	uint bs = byte_size;
}

void IVP_Compact_Surface::byte_swap_all(IVP_BOOL swap_points, int point_estimate)
{
// HL2U: "swap first, then walk" is the order for a big-endian host reading
// little-endian data - the 360's case, where the compiler predefined
// __POWERPC__. devkitPPC's GCC predefines __PPC__ instead, so on Espresso
// neither this nor the WIN32 branch was compiled and byte_swap_all swapped
// nothing but points: the first offset_ledgetree_root it followed was still
// in disk order and it faulted (docs/PHYSICS.md, run 1). VALVE_BIG_ENDIAN is
// this tree's own big-endian define.
#if defined (__POWERPC__) || defined( VALVE_BIG_ENDIAN )
	byte_swap();
#endif

	// Recurse
	const IVP_Compact_Ledgetree_Node* ltn = get_compact_ledge_tree_root();
	if (ltn)
	{
		if (swap_points)
		{
			// IVP_U_BigVector is a pointer array
			IVP_U_BigVector<IVP_Compact_Poly_Point> swapped_points(point_estimate);

			// HL2U: the root's hull is no longer swapped here. On the swap-first
			// path this read the root node's offset_compact_ledge before the node
			// itself was swapped (wood_crate001a.phy: 0xb0feffff, the disk-order -336),
			// and faulted (docs/PHYSICS.md, run 2). The node walk below now swaps
			// every node's ledge, this one included - see
			// IVP_Compact_Ledgetree_Node::byte_swap_all.

			//
			// recursively swap the ledgetree
			//
			const_cast<IVP_Compact_Ledgetree_Node*>(ltn)->byte_swap_all(&swapped_points);
#if 0   // HL2U: noisy debug print during physics precache
			printf("Found %d unique points\n", swapped_points.len());
#endif
		}
		else
			const_cast<IVP_Compact_Ledgetree_Node*>(ltn)->byte_swap_all(NULL);
	}

#if defined (WIN32)
	byte_swap();
#endif
}


