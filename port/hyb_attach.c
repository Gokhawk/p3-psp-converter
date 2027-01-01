/* hyb_attach.c (2026-12-24): binds the frames of a loaded model to the nodes of its skeleton (RenderWare RpHAnim). Retail 00466640 and its callback
   00465930 compare each frame with every node and ask for the frame's id again at each one (a call; the id is plugin data and does not change in
   the loop). PSP test 31: 67 ms each in frames 3546 and 4620 (219 and 235 ms long). Asked once a frame here; the rest is the same. The callback's
   address is a constant in retail's code, so the starting function is replaced, not the callback. */
typedef struct { int id, index, flags; void *frame; } Node;
typedef struct { int flags, n, w2, w3; Node *node; void *root; } Hier;
int func_00466720(void *frame); /* the frame's id */
void RwFrameUpdateObjects(void *frame);
void *func_004cb6e0(void *frame, void *(*cb)(void *, void *), void *data); /* RwFrameForAllChildren */
void *__real_func_00466640(void *hier);
int p4_attach_fast = 1;

static void *attach(void *frame, void *hier)
{
    Hier *h = hier;
    int n = h->n;
    if (n > 0) {
        int id = func_00466720(frame);
        for (Node *k = h->node, *e = k + n; k < e; k++)
            if (k->id == id)
                k->frame = frame;
    }
    RwFrameUpdateObjects(frame);
    func_004cb6e0(frame, attach, hier);
    return frame;
}

void *__wrap_func_00466640(void *hier)
{
    if (!p4_attach_fast)
        return __real_func_00466640(hier);
    attach(((Hier *)hier)->root, hier);
    return hier;
}
