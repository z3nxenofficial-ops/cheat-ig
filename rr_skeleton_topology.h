#ifndef RR_SKELETON_TOPOLOGY_H
#define RR_SKELETON_TOPOLOGY_H
#include "rr_cham_types.h"
/* One display graph for reader samples, skeleton strokes and mesh colors.
   Finger, face, twist and attachment helpers never become separate limbs. */
#define RR_BODY_LINK_COUNT 23
static const unsigned char rr_body_links[RR_BODY_LINK_COUNT][2]={
    {0,1},{1,2},{2,3},{3,4},{4,5},
    {2,39},{39,40},{40,41},{41,42},
    {2,59},{59,60},{60,61},{61,62},
    {0,84},{84,85},{85,86},{86,87},{87,88},
    {0,89},{89,90},{90,91},{91,92},{92,93}
};
#endif
