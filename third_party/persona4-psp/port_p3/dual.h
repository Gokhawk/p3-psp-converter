/* dual.h (P3FES port, 2026-12-25): RpMatFX dual textures (effects 4 and 6: the shadows, light pools and window light
   on a field's ground). The PS2 draws every batch of such a material twice (PCSX2 GS dumps of 7/20, the hotel hall and the
   beach): first as any other material, then on context 2 with the same positions and colours, the second texture, the
   second UV set, ALPHA 0x44 (src alpha, 1 - src alpha; from the material's two blend modes), no alpha test, depth GEQUAL and
   depth write. The port drew only the first pass: the beach was almost white and the hall fully lit.
   Here the second pass is a geometry of its own (the source's vertices and colours, its second UV set, only the dual
   meshes, stand-in materials with the second texture) and takes the ordinary way: a prepared list, or draw_meshes with
   its guard band. Base and second pass both keep float positions (sl_env_base), so GEQUAL holds.
   p4_matfx_dual 0: no second pass, as before. */
int p4_matfx_dual = 1;
extern int iGpffffba48;
static const unsigned char *matfx_dual_entry(const Material *material)
{
    if (!p4_matfx_dual || !material || fp_owns_material(material))
        return 0;
    const unsigned char *p = *(const unsigned char *const *)((const char *)material + iGpffffba48);
    if (!p)
        return 0;
    unsigned effects = *(const unsigned *)(p + 0x80);
    if (effects != 4 && effects != 6)
        return 0;
    for (int i = 0; i < 2; i++) {
        const unsigned char *e = p + i * 0x40;
        if (*(const int *)(e + 0x20) == 4) {
            void **texture = *(void ***)e;
            return texture && *texture ? e : 0;
        }
    }
    return 0;
}
P4_HOT static int matfx_geometry_dual(const Geometry *g)
{
    if (!p4_matfx_dual || !g->numTexCoordSets)
        return 0;
    const Mesh *m = (const Mesh *)((const char *)g->mesh + sizeof(MeshHeader) + g->mesh->firstMeshOffset);
    for (unsigned i = 0; i < g->mesh->numMeshes; i++)
        if (m[i].numIndices > 0 && matfx_dual_entry(m[i].material))
            return 1;
    return 0;
}
/* the second texture's own transform (effect 6); 0: none, or the identity */
static const Matrix *dual_matrix(const Material *material)
{
    const unsigned char *p = *(const unsigned char *const *)((const char *)material + iGpffffba48);
    for (int i = 0; i < 2; i++) {
        const unsigned char *e = p + i * 0x40;
        if (*(const int *)(e + 0x20) == 5) {
            const Matrix *m = *(const Matrix *const *)(e + 4);
            if (m && (m->right.x != 1 || m->right.y != 0 || m->up.x != 0 || m->up.y != 1 || m->pos.x != 0 || m->pos.y != 0))
                return m;
        }
    }
    return 0;
}
static unsigned dual_blend(const unsigned char *e) /* rwBLEND source, destination -> the GS's ALPHA */
{
    int dst = *(const int *)(e + 8);
    return dst == 2 ? BLEND_ADD : BLEND_NORMAL;
}
enum { DUAL_SLOTS = 128, DUAL_TAIL = 128 };
/* a stand-in material with room for the plugins' words: all 0, or a UV transform of its own */
typedef union { Material m; unsigned char room[DUAL_TAIL]; } DualMaterial;
typedef struct { unsigned char fx[0x84]; } DualFx;
typedef struct {
    Geometry fake;
    MorphTarget target;
    MeshHeader header;
    Mesh mesh[]; /* count, then the materials and their transforms */
} DualPart;
typedef struct DualSet {
    const Geometry *g;
    const void *verts, *uv, *prelit, *header;
    unsigned serial, stamp;
    int count, nverts;
    DualPart *part;
    DualMaterial *mat;
    DualFx *fx;
    unsigned short *index; /* the source mesh of each */
} DualSet;
static DualSet *dual_table;
static unsigned dual_atomics, dual_lists, dual_plain, dual_built, dual_refused[4], dual_uv, dual_verts;
static void dual_drop(DualSet *s)
{
    free(s->part);
    memset(s, 0, sizeof *s);
}
static unsigned dual_blend_of(const Geometry *g, const DualSet *s)
{
    const Mesh *m = (const Mesh *)((const char *)g->mesh + sizeof(MeshHeader) + g->mesh->firstMeshOffset);
    return dual_blend(matfx_dual_entry(m[s->index[0]].material));
}
/* the meshes of g with this blend; blend: BLEND_NORMAL or BLEND_ADD */
static __attribute__((noinline, cold)) int dual_build(DualSet *s, const Geometry *g, unsigned blend)
{
    const Mesh *m = (const Mesh *)((const char *)g->mesh + sizeof(MeshHeader) + g->mesh->firstMeshOffset);
    int n = 0, nm = g->mesh->numMeshes;
    for (int i = 0; i < nm; i++) {
        const unsigned char *e = m[i].numIndices > 0 ? matfx_dual_entry(m[i].material) : 0;
        n += e && dual_blend(e) == blend;
    }
    if (!n || iGpffffba48 > DUAL_TAIL - 4)
        return 0;
    unsigned head = (sizeof(DualPart) + n * sizeof(Mesh) + 15) & ~15u, mats = n * sizeof(DualMaterial), fx = n * sizeof(DualFx);
    char *block = calloc(1, head + mats + fx + n * 2);
    if (!block)
        return 0;
    s->part = (DualPart *)block, s->mat = (DualMaterial *)(block + head), s->fx = (DualFx *)(block + head + mats);
    s->index = (unsigned short *)(block + head + mats + fx);
    DualPart *p = s->part;
    int k = 0;
    for (int i = 0; i < nm; i++) {
        const unsigned char *e = m[i].numIndices > 0 ? matfx_dual_entry(m[i].material) : 0;
        if (!e || dual_blend(e) != blend)
            continue;
        p->mesh[k] = m[i], p->mesh[k].material = &s->mat[k].m;
        p->header.totalIndices += m[i].numIndices;
        s->index[k++] = i;
    }
    p->header.flags = g->mesh->flags, p->header.numMeshes = n, p->header.serial = g->mesh->serial;
    p->header.firstMeshOffset = (char *)p->mesh - (char *)(&p->header + 1);
    p->fake = *g;
    p->fake.locked = 1; /* anything kept for an earlier geometry at this address is made again */
    p->fake.numTexCoordSets = 1;
    p->fake.texCoords[0] = g->texCoords[g->numTexCoordSets > 1 ? 1 : 0];
    p->fake.mesh = &p->header, p->fake.repEntry = 0, p->fake.morphTarget = &p->target;
    p->target = *g->morphTarget, p->target.parentGeom = &p->fake;
    s->g = g, s->verts = g->morphTarget->verts, s->uv = p->fake.texCoords[0], s->prelit = g->preLit, s->header = g->mesh;
    s->serial = g->mesh->serial, s->count = n, s->nverts = g->numVertices, s->stamp = cache_frame;
    dual_built++;
    return 1;
}
static DualSet *dual_find(const Geometry *g, unsigned blend)
{
    if (!dual_table && !(dual_table = calloc(DUAL_SLOTS, sizeof *dual_table)))
        return 0;
    unsigned h = (((unsigned)g >> 4) * 2654435761u >> 16) + (blend == BLEND_ADD);
    DualSet *old = 0;
    for (int i = 0; i < 8; i++) {
        DualSet *s = &dual_table[(h + i) % DUAL_SLOTS];
        if (s->g == g && s->serial == g->mesh->serial && s->header == g->mesh && s->verts == g->morphTarget->verts && s->nverts == g->numVertices &&
            s->prelit == g->preLit && s->uv == g->texCoords[g->numTexCoordSets > 1 ? 1 : 0] && dual_blend_of(g, s) == blend)
            return s;
        if (s->stamp + 1 < cache_frame && (!old || s->stamp < old->stamp)) /* not drawn in this frame or the last */
            old = s;
    }
    if (!old)
        return 0;
    dual_drop(old);
    return dual_build(old, g, blend) ? old : 0;
}
/* after the base pass of g. locked: the geometry's lock flags before that pass (it clears them) */
P4_HOT static void dual_pass(const Geometry *g, const Matrix *model, const V3 *normals, int locked)
{
    const Mesh *m = (const Mesh *)((const char *)g->mesh + sizeof(MeshHeader) + g->mesh->firstMeshOffset);
    unsigned blends = 0;
    for (unsigned i = 0; i < g->mesh->numMeshes; i++) {
        const unsigned char *e = m[i].numIndices > 0 ? matfx_dual_entry(m[i].material) : 0;
        blends |= !e ? 0 : dual_blend(e) == BLEND_ADD ? 2 : 1;
    }
    dual_atomics++;
    for (int b = 0; b < 2; b++) {
        if (!(blends >> b & 1))
            continue;
        unsigned blend = b ? BLEND_ADD : BLEND_NORMAL;
        DualSet *s = dual_find(g, blend);
        if (!s) {
            dual_refused[0]++;
            continue;
        }
        s->stamp = cache_frame;
        DualPart *p = s->part;
        int moves = 0;
        for (int k = 0; k < s->count; k++) {
            const Material *from = m[s->index[k]].material;
            const unsigned char *e = matfx_dual_entry(from);
            Material *to = &s->mat[k].m;
            to->colour = from->colour, to->ambient = from->ambient, to->specular = from->specular, to->diffuse = from->diffuse;
            to->texture = e ? *(void *const *)e : 0;
            const Matrix *uv = dual_matrix(from);
            unsigned char *fx = 0;
            if (uv) {
                fx = s->fx[k].fx;
                *(const Matrix **)fx = uv, *(int *)(fx + 0x20) = 5, *(unsigned *)(fx + 0x80) = 5;
                moves = 1;
            }
            *(unsigned char **)(s->mat[k].room + iGpffffba48) = fx;
        }
        p->fake.flags = g->flags;
        p->fake.locked |= locked;
        memcpy(p->target.sphere, g->morphTarget->sphere, sizeof p->target.sphere);
        p->target.normals = g->morphTarget->normals;
        unsigned old_blend = sky_state[2], old_test = sky_state[3];
        sky_state[2] = blend, sky_state[3] = old_test & ~0x3001u;
        int taken = 0;
        if (!moves) {
            int base = sl_env_base;
            sl_env_base = 1;
            taken = sl_try(&p->fake, &p->fake, model, normals);
            sl_env_base = base;
        }
        dual_uv += moves, dual_verts += s->nverts;
        if (taken)
            dual_lists++;
        else {
            dual_plain++;
            draw_geometry = &p->fake;
            draw_meshes(&p->header, p->target.verts, p->fake.texCoords[0], p->fake.preLit, p->fake.numVertices, model, p->fake.flags & 0x40, normals,
                        p4_guard_sphere ? p->target.sphere : 0);
            draw_geometry = 0;
        }
        sky_state[2] = old_blend, sky_state[3] = old_test;
    }
}
static void dual_report(void)
{
    if (dual_atomics || dual_refused[0] || dual_refused[1])
        p4_log("matfx dual %d atomics %u lists %u plain %u moving %u vertices %u built %u refused %u skinned %u\n", p4_matfx_dual, dual_atomics, dual_lists,
               dual_plain, dual_uv, dual_verts, dual_built, dual_refused[0], dual_refused[1]);
    dual_atomics = dual_lists = dual_plain = dual_uv = dual_verts = dual_built = dual_refused[0] = dual_refused[1] = 0;
}
