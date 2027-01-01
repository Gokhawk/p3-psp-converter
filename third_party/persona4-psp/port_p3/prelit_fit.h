/* prelit_fit.h (P3FES port, 2026-12-25): the PS2 lights a prelit vertex as min(1, prelight + lights) x material; the GE clamps
   after the material colour, so where prelight + lights pass 1 a field's 0.706 grey materials came out up to 1.4 times too
   bright (the sand of 7/20 was white). The prelight of such vertices is lowered once to 1 - lights: the GE's sum is then the
   PS2's. Checked against PCSX2 GS dumps (hall and beach of 7/20: every matched vertex within 1 of 128).
   Only lit, unskinned geometries whose material is not white; the original colours are kept, and when the scene's light has
   changed and stayed the same between two looks (16 frames) the fit is made again. An instance with another rotation shares
   the first one's fit. p4_prelit_fit 0: off. */
int p4_prelit_fit = 1;
typedef struct { const Geometry *g; const unsigned *pre; unsigned *orig; int n; unsigned light, next, looked; } PrelitFit;
enum { PF_SLOTS = 1024, PF_PROBE = 8 };
static PrelitFit *pf_table; /* heap: .bss is full */
static unsigned pf_fits, pf_changed, pf_kept_bytes, pf_full, pf_us, pf_us_max;
static inline unsigned pf_hash(const Geometry *g) { return (unsigned)g * 2654435761u >> 22; }
static PrelitFit *pf_find(const Geometry *g)
{
    if (!pf_table)
        return 0;
    unsigned h = pf_hash(g);
    for (int i = 0; i < PF_PROBE; i++)
        if (pf_table[(h + i) & (PF_SLOTS - 1)].g == g)
            return &pf_table[(h + i) & (PF_SLOTS - 1)];
    return 0;
}
static void pf_clear(PrelitFit *e)
{
    if (e->orig)
        pf_kept_bytes -= e->n * 4, free(e->orig);
    memset(e, 0, sizeof *e);
}
/* RpGeometryDestroy, and a lock of the prelight (the game writes it) */
static void prelit_forget(const Geometry *g)
{
    PrelitFit *e = pf_find(g);
    if (e)
        pf_clear(e);
}
static __attribute__((noinline)) void pf_make(PrelitFit *e, Geometry *g, const V3 *normals, const Matrix *model, const SceneLight *light)
{
    unsigned t0 = sceKernelGetSystemTimeLow();
    unsigned *pre = g->preLit;
    int changed = 0;
    if (e->orig) { /* another light: from the original again */
        memcpy(pre, e->orig, e->n * 4);
        changed = 1;
    }
    const Mesh *m = (const Mesh *)((const char *)g->mesh + sizeof(MeshHeader) + g->mesh->firstMeshOffset);
    for (unsigned i = 0; i < g->mesh->numMeshes; i++) {
        const Material *t = m[i].material;
        if (!t || (t->colour & 0xffffff) == 0xffffff)
            continue;
        ShadeSetup k;
        shade_setup(&k, model, t, light);
        float most[3] = { k.ambient[0], k.ambient[1], k.ambient[2] };
        for (int l = 0; l < k.lights; l++)
            for (int c = 0; c < 3; c++)
                most[c] += k.directional[l][c];
        unsigned safe[3];
        for (int c = 0; c < 3; c++)
            safe[c] = most[c] >= 255 ? 0 : (unsigned)(255 - most[c]); /* at or under it nothing can pass 1 */
        for (int q = 0; q < m[i].numIndices; q++) {
            int j = m[i].indices[q];
            unsigned p = pre[j];
            if ((p & 255) <= safe[0] && (p >> 8 & 255) <= safe[1] && (p >> 16 & 255) <= safe[2])
                continue;
            unsigned lit = shade_fast(0, &normals[j], &k), out = p & 0xff000000;
            for (int s = 0; s < 24; s += 8) {
                unsigned room = 255 - (lit >> s & 255), v = p >> s & 255;
                out |= (v < room ? v : room) << s;
            }
            if (out == p)
                continue;
            if (!e->orig) { /* the first one: keep the colours as they are */
                if (!(e->orig = malloc(e->n * 4)))
                    return;
                memcpy(e->orig, pre, e->n * 4), pf_kept_bytes += e->n * 4;
            }
            pre[j] = out, changed = 1;
        }
    }
    if (changed)
        g->locked |= 8, pf_changed++; /* rpGEOMETRYLOCKPRELIGHT: lists and mesh caches are made again */
    pf_fits++;
    unsigned us = sceKernelGetSystemTimeLow() - t0;
    pf_us += us;
    if (us > pf_us_max)
        pf_us_max = us;
}
P4_HOT static void prelit_fit(Geometry *g, const V3 *normals, const Matrix *model)
{
    PrelitFit *e = pf_find(g);
    if (e && e->pre == g->preLit && e->n == g->numVertices && cache_frame < e->next)
        return;
    if (e && (e->pre != g->preLit || e->n != g->numVertices))
        pf_clear(e), e = 0;
    SceneLight light = scene_lights();
    unsigned key = hash_words(2166136261u, &light, sizeof light) | 1;
    if (!e) {
        if (!pf_table && !(pf_table = calloc(PF_SLOTS, sizeof *pf_table)))
            return;
        unsigned h = pf_hash(g);
        for (int i = 0; i < PF_PROBE && !e; i++)
            if (!pf_table[(h + i) & (PF_SLOTS - 1)].g)
                e = &pf_table[(h + i) & (PF_SLOTS - 1)];
        if (!e) {
            pf_full++;
            return;
        }
        *e = (PrelitFit){ .g = g, .pre = g->preLit, .n = g->numVertices, .light = key, .looked = key };
        pf_make(e, g, normals, model, &light);
    } else if (key != e->light && key == e->looked) {
        e->light = key;
        pf_make(e, g, normals, model, &light);
    }
    e->looked = key, e->next = cache_frame + 16;
}
static void prelit_report(void)
{
    if (pf_fits || pf_full)
        p4_log("prelit fit %d: looks %u changed %u kept %u bytes, no slot %u, %u us, longest %u\n", p4_prelit_fit, pf_fits, pf_changed, pf_kept_bytes, pf_full,
               pf_us, pf_us_max);
    pf_fits = pf_changed = pf_full = pf_us = pf_us_max = 0;
}
