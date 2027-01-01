/* The game looks an attach point's frame up by its bone number for every weapon, shadow and effect, every frame. Retail walks the
   whole skeleton through a callback, also after the frame was found (0.65 of a heavy battle frame's 47 ms, PSP test 65).
   Here the answers are kept until a frame tree or a bone number changes anywhere: only the six functions below do that
   (RenderWare's clone, destroy, add and remove child, RpHAnimFrameSetID). */
#include "hyb_layout.h"
void hyb_log(const char *fmt, ...);
#define ID_OFFSET (*(const int *)(HYB_GP - 17856)) /* RpHAnim's plugin block in a frame */
#define ID_OF(f) (*(const int *)((f) + id_at))
int p4_frame_keep = 1; /* 0: walked each time */
volatile unsigned hyb_frames_changed = 1; /* read by hanim.h too */
#define frames_changed hyb_frames_changed
unsigned hyb_frame_hits, hyb_frame_walks;
#define TREE_CHANGE(a) \
    int p4r_##a(int, int, int, int); \
    int func_##a(int x, int y, int z, int w) \
    { \
        frames_changed++; \
        int r = p4r_##a(x, y, z, w); \
        frames_changed++; \
        return r; \
    }
TREE_CHANGE(004cab70)
TREE_CHANGE(004cae40)
TREE_CHANGE(004cb350)
TREE_CHANGE(004cb420)
TREE_CHANGE(004cb590)
TREE_CHANGE(00466710)

/* mdlFindFrameById's order: a match ends its row of brothers, the rows above go on, so the last match counts */
static char *walk(char *frame, int id, int id_at, char *found)
{
    for (char *c = *(char **)(frame + 152), *next; c; c = next) {
        next = *(char **)(c + 156);
        if (ID_OF(c) == id)
            return c;
        if (*(char **)(c + 152))
            found = walk(c, id, id_at, found);
    }
    return found;
}
typedef struct { char *volatile root; char *volatile frame; volatile int id; volatile unsigned changed; } Kept;
static Kept kept[256] __attribute__((aligned(64)));
#ifdef HYB_BTLTEST
extern void *func_004cb6e0(void *frame, void *callback, void *data);
extern void *mdlFindFrameById(void *object, void *data);
#endif
void *hyb_find_frame(char *root, int id)
{
    int id_at = ID_OFFSET;
    if (ID_OF(root) == id)
        return root;
    unsigned changed = frames_changed;
    Kept *k = &kept[((unsigned)root >> 4 ^ (unsigned)root >> 11 ^ (unsigned)id * 37) & 255];
    char *frame = k->frame; /* read before the keys: another thread may put its own answer here */
    if (p4_frame_keep && k->root == root && k->id == id && k->changed == changed)
        hyb_frame_hits++;
    else {
        frame = walk(root, id, id_at, 0);
        k->root = 0;
        k->frame = frame, k->id = id, k->changed = changed;
        k->root = root;
        hyb_frame_walks++;
    }
#ifdef HYB_BTLTEST
    static unsigned wrong;
    struct { void *frame; int id; } s = { 0, id }; /* MdlFrameSearch */
    func_004cb6e0(root, mdlFindFrameById, &s);
    if (s.frame != frame && wrong++ < 8)
        hyb_log("FRAME FIND DIFF root %p id %d: %p, retail %p\n", (void *)root, id, (void *)frame, s.frame);
#endif
    return frame;
}
