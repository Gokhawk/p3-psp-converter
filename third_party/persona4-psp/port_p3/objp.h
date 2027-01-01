/* persona4-psp port/objp.h (MIT, ../LICENSE): falling objects (ObjectParticleDraw, the petals at the school gate) in batches.
   Included by rwsky.c after fx_direct.h.

   The game draws every object as a whole clump: colour into the materials, RwMatrixRotate, multiply, scale, translate, frame
   transform, RpClumpRender. School entrance in April: ~400 petals of 4 corners a frame, ~23 us each. Here the corners of up to
   OBJP_BATCH objects are transformed on the CPU into one array (the object's colour in the vertices) and drawn at once, in the
   game's order. A lit object (p4_light_prelit) gets the GE's sum here: emissive + material x vertex + the directional lights by
   the face's normal; where the first two already reach white the normals do not matter and its two faces share their corners.
   Only for what that cannot change: one unskinned mesh, no pixel mask, no destination alpha test, and an
   alpha test whose outcome does not depend on the object. An object that may cross the near plane or the guard band is drawn
   by the game's own code, between two batches. p4_objp 0: every object by the game's code. */
int p4_objp = 1;
enum { OBJP_BATCH = 128, OBJP_CORNERS = 16, OBJP_INDICES = 48, OBJP_SETS = 4 };
typedef struct { unsigned short tri[OBJP_INDICES]; int n, corners; unsigned short *idx; } ObjpSet;
typedef struct { V3 p, normal; float u, v; unsigned lit; } ObjpCorner;
typedef struct { const ObjpSet *set; int corners; ObjpCorner c[OBJP_CORNERS]; } ObjpShape;
static struct {
    int on, skip, n, room, left, lights;
    void *atomic, *frame;
    Geometry *g;
    Material *material;
    ObjpShape shape[2], *now; /* 0: normals left out, 1: a corner for each normal (lit objects) */
    float radius, near;
    unsigned colour, white_of; /* white: the colour (white_of) needs no normals */
    int white, white_known;
    SceneLight light;
    int modulate, tail;
    Matrix last;
    Vertex3D *v;
} objp;
static ObjpSet objp_sets[OBJP_SETS];
static unsigned objp_batches, objp_objects, objp_out, objp_old, objp_no, objp_why;
void *RpClumpForAllAtomics(void *clump, void *(*callback)(void *, void *), void *data);
void *RwFrameTransform(void *frame, const Matrix *m, int combine);

static void *objp_atomic(void *atomic, void *count)
{
    objp.atomic = atomic;
    ++*(int *)count;
    return atomic;
}

/* The index list of OBJP_BATCH objects with these triangles: made once, never rewritten (the GE may be reading it). */
static const ObjpSet *objp_set(const unsigned short *tri, int n, int corners)
{
    for (int i = 0; i < OBJP_SETS; i++) {
        ObjpSet *s = &objp_sets[i];
        if (s->idx && s->n == n && s->corners == corners && !memcmp(s->tri, tri, n * sizeof *tri))
            return s;
        if (s->idx)
            continue;
        unsigned bytes = OBJP_BATCH * n * sizeof *tri;
        if (!(s->idx = memalign(64, (bytes + 63) & ~63)))
            return 0;
        for (int k = 0; k < OBJP_BATCH; k++)
            for (int j = 0; j < n; j++)
                s->idx[k * n + j] = k * corners + tri[j];
        sceKernelDcacheWritebackRange(s->idx, bytes);
        memcpy(s->tri, tri, n * sizeof *tri);
        s->n = n, s->corners = corners;
        return s;
    }
    return 0;
}

/* The mesh as a triangle list over its distinct corners; by_normal: corners with different normals stay apart. */
static int objp_shape(ObjpShape *o, const Geometry *g, const Mesh *mesh, const Matrix *rel, int by_normal)
{
    const V3 *position = g->morphTarget->verts, *normals = by_normal ? g->morphTarget->normals : 0;
    float (*uv)[2] = g->numTexCoordSets ? g->texCoords[0] : 0;
    int strip = (g->mesh->flags & MESH_PRIM_MASK) == MESH_TRISTRIP, corners = 0, n = 0;
    int triangles = strip ? mesh->numIndices - 2 : mesh->numIndices / 3;
    unsigned short tri[OBJP_INDICES];
    for (int t = 0; t < triangles; t++) {
        const unsigned short *in = mesh->indices + (strip ? t : t * 3);
        int c[3] = { in[0], in[1], in[2] };
        if (strip && (c[0] == c[1] || c[1] == c[2] || c[0] == c[2]))
            continue;
        if (strip && t & 1) { int s = c[1]; c[1] = c[2], c[2] = s; }
        if (n + 3 > OBJP_INDICES)
            return 10;
        for (int k = 0; k < 3; k++) {
            if (c[k] >= g->numVertices)
                return 11;
            ObjpCorner e;
            memset(&e, 0, sizeof e);
            e.p = position[c[k]];
            e.u = uv ? uv[c[k]][0] : 0, e.v = uv ? uv[c[k]][1] : 0;
            e.lit = g->preLit ? double_colour(g->preLit[c[k]]) : normals ? 0xff000000 : 0xffffffff;
            if (e.u < -16 || e.u > 16 || e.v < -16 || e.v > 16) /* the usual path shifts such coordinates */
                return 12;
            if (rel) {
                const Matrix *m = rel;
                V3 p = e.p;
                e.p.x = p.x * m->right.x + p.y * m->up.x + p.z * m->at.x + m->pos.x;
                e.p.y = p.x * m->right.y + p.y * m->up.y + p.z * m->at.y + m->pos.y;
                e.p.z = p.x * m->right.z + p.y * m->up.z + p.z * m->at.z + m->pos.z;
            }
            if (normals) {
                V3 p = normals[c[k]];
                if (rel) {
                    const Matrix *m = rel;
                    V3 q = p;
                    p.x = q.x * m->right.x + q.y * m->up.x + q.z * m->at.x;
                    p.y = q.x * m->right.y + q.y * m->up.y + q.z * m->at.y;
                    p.z = q.x * m->right.z + q.y * m->up.z + q.z * m->at.z;
                }
                float d = sqrtf(p.x * p.x + p.y * p.y + p.z * p.z);
                if (!(d > 0))
                    return 13;
                e.normal.x = p.x / d, e.normal.y = p.y / d, e.normal.z = p.z / d;
            }
            int j = 0;
            while (j < corners && memcmp(&o->c[j], &e, sizeof e))
                j++;
            if (j == corners) {
                if (corners == OBJP_CORNERS)
                    return 14;
                o->c[corners++] = e;
            }
            tri[n++] = j;
        }
    }
    o->corners = corners;
    return n && (o->set = objp_set(tri, n, corners)) ? 0 : 15;
}

/* Why the clump cannot be batched (0: it can); fills objp. */
static int objp_check(void *clump)
{
    int atomics = 0;
    if (!p4_objp || !clump || !current_camera || rtt_target || shadow_shear_m || p4_probe_flags || pixel_mask || !p4_guard_clip || !p4_guard_world)
        return 1;
    unsigned test = sky_state[3], atst = test >> 1 & 7, afail = test >> 12 & 3;
    if ((test & 1) && (test & 1u << 14 || atst > 1 || (atst == 0 && afail && (afail == 3 || render_state[RS_ZWRITE]))))
        return 2;
    RpClumpForAllAtomics(clump, objp_atomic, &atomics);
    if (atomics != 1)
        return 3;
    const char *a = objp.atomic;
    Geometry *g = *(Geometry **)(a + ATOMIC_GEOMETRY);
    if (!(a[2] & 4) || *(void *const *)(a + 0x48) != (void *)func_00490860 || !g || (g->flags & GEOMETRY_NATIVE) || !g->mesh || !g->morphTarget ||
        !g->morphTarget->verts || g->numMorphTargets != 1 || g->mesh->numMeshes != 1 || g->numVertices <= 0 || g->numVertices > 64)
        return 4;
    if (PTANK_OF_ATOMIC(objp.atomic) || SKIN_OF_GEOMETRY(g) || matfx_geometry_env(g) || matfx_geometry_uv(g) || matfx_geometry_dual(g) || fx_marked(objp.atomic) || (gs_n && gs_find(g)))
        return 5;
    /* the light rules of atomic_render_body */
    objp.lights = g->morphTarget->normals && ((g->flags & 0x20 && g->preLit && (p4_light_prelit || geometry_black(g))) ||
                  (p4_light_unprelit && (g->flags & 0x2c) == 0x20) || (p4_light_char && (g->flags & 0x2c) == 0x24));
    if (objp.lights && (!p4_ge_light || !(g->flags & 0x40)))
        return 6;
    objp.frame = *(void *const *)((const char *)clump + 4);
    const char *frame = *(char *const *)(a + ATOMIC_FRAME);
    if (!objp.frame || !frame || *(void *const *)((const char *)objp.frame + 4))
        return 8;
    const Matrix *rel = 0;
    if (frame != objp.frame) {
        if (*(void *const *)(frame + 4) != objp.frame)
            return 9;
        rel = (const Matrix *)(frame + 16);
    }
    const Mesh *mesh = (const Mesh *)((const char *)g->mesh + sizeof(MeshHeader) + g->mesh->firstMeshOffset);
    if (!mesh->material)
        return 9;
    for (int i = 0; i <= objp.lights; i++) {
        int why = objp_shape(&objp.shape[i], g, mesh, rel, i);
        if (why)
            return why;
    }
    float far = 0;
    for (int j = 0; j < objp.shape[0].corners; j++) {
        V3 p = objp.shape[0].c[j].p;
        float d = p.x * p.x + p.y * p.y + p.z * p.z;
        far = d > far ? d : far;
    }
    objp.radius = sqrtf(far) * 1.001f;
    objp.g = g, objp.material = mesh->material, objp.modulate = (g->flags & 0x40) != 0, objp.white_known = 0;
    objp.near = *(const float *)((const char *)current_camera + CAMERA_NEAR) * 1.01f;
    if (objp.lights)
        objp.light = scene_lights();
    return 0;
}

/* A lit corner before the directional lights: emissive + material x vertex (bind_ge_light_body), not yet limited. */
static inline int objp_ambient(unsigned colour, unsigned lit, int k)
{
    int mc = colour >> k * 8 & 255;
    return (int)byte_colour((float)mc * objp.material->ambient * (&objp.light.ambient.x)[k] + 0.5f) + (mc * (int)(lit >> k * 8 & 255) + 127) / 255;
}
static int objp_white(unsigned colour)
{
    if (!objp.white_known || ((objp.white_of ^ colour) & 0xffffff)) {
        objp.white_known = 1, objp.white_of = colour, objp.white = 1;
        for (int j = 0; j < objp.shape[0].corners; j++)
            for (int k = 0; k < 3; k++)
                objp.white &= objp_ambient(colour, objp.shape[0].c[j].lit, k) >= 255;
    }
    return objp.white;
}
static unsigned objp_lit(unsigned colour, const ObjpCorner *c, const Matrix *m)
{
    float x = c->normal.x, y = c->normal.y, z = c->normal.z, sum[3];
    float nx = x * m->right.x + y * m->up.x + z * m->at.x, ny = x * m->right.y + y * m->up.y + z * m->at.y, nz = x * m->right.z + y * m->up.z + z * m->at.z;
    float len = sqrtf(nx * nx + ny * ny + nz * nz);
    for (int k = 0; k < 3; k++)
        sum[k] = objp_ambient(colour, c->lit, k);
    for (int i = 0; i < SCENE_DIRS && len > 0; i++) {
        const V3 *d = scene_dir(&objp.light, i);
        const float *dc = &scene_dir_colour(&objp.light, i)->x;
        float dl = sqrtf(d->x * d->x + d->y * d->y + d->z * d->z);
        float dot = dl > 0 ? -(nx * d->x + ny * d->y + nz * d->z) / (len * dl) : 0;
        if (dot > 0)
            for (int k = 0; k < 3; k++)
                sum[k] += dot * byte_colour((float)(colour >> k * 8 & 255) * objp.material->diffuse * dc[k] + 0.5f);
    }
    unsigned out = ((colour >> 24) * (c->lit >> 24) + 127) / 255 << 24;
    for (int k = 0; k < 3; k++)
        out |= (sum[k] >= 255 ? 255u : (unsigned)sum[k]) << k * 8;
    return out;
}

/* mdlEffect.c (patches.txt): before the objects of one emitter. */
int p4_objp_begin(void *clump, int count)
{
    objp.n = 0, objp.v = 0, objp.tail = 0, objp.left = count;
    objp.skip = SKIPPING;
    int why = objp.skip ? !p4_objp : objp_check(clump);
    objp.on = !why;
    if (why)
        objp_no++, objp_why = why;
    else if (!objp.skip)
        guard_world_planes();
    return objp.on;
}

static void objp_flush(void)
{
    if (!objp.n)
        return;
    int count = objp.n * objp.now->corners;
    if (objp.v + objp.room * objp.now->corners == vertex_pool + vertex_used) /* what the batch did not need goes back */
        vertex_used -= (objp.room - objp.n) * objp.now->corners;
    if (list_room_id(LK_3D, objp.atomic, objp.g, 0)) {
        begin_frame();
        ib_before(0);
        gu_dirty();
        cull_atomic_flags = (int)(objp.g->flags & 0xffff), cull_atomic_field = 0; /* bind_depth: the triangles keep their winding */
        mesh_state(0, 0);
        st_enable(GU_LIGHTING, 0);
        draw_prelit = 0, draw_count = count, draw_prelit_min = -1, draw_alpha_known = 1;
        draw_material_alpha = objp.colour >> 24;
        bind_mask(255);
        bind_raster(objp.material->texture ? *(void **)objp.material->texture : 0, GU_REPEAT);
        sceKernelDcacheWritebackRange(objp.v, count * sizeof *objp.v);
        draw_site = DS_FX;
        draw_tested(GU_TRIANGLES, VT_3D, objp.n * objp.now->set->n, objp.now->set->idx, objp.v);
        draw_site = DS_OTHER;
        objp_batches++, objp_objects += objp.n;
        atomics_drawn += objp.n;
    }
    objp.n = 0, objp.v = 0;
}

/* The object's matrix as ObjectParticleDraw makes it: rotation (degrees about an axis; below 0 in "turn": none), the emitter's
   rotation (base, may be 0), one scale, then the place. */
static void objp_matrix(Matrix *m, const V3 *axis, float turn, float degrees, const Matrix *base, float scale, const float *place)
{
    m->right.x = m->up.y = m->at.z = 1, m->right.y = m->right.z = m->up.x = m->up.z = m->at.x = m->at.y = 0;
    if (!(turn < 0)) {
        float x = axis->x, y = axis->y, z = axis->z, d = x * x + y * y + z * z, s, c;
        d = d > 0 ? 1.0f / sqrtf(d) : 1.0f;
        x *= d, y *= d, z *= d;
        float q = degrees * (1.0f / 90.0f); /* quarter turns, reduced to one turn: the VFPU loses precision on large ones */
        q -= 4.0f * floorf(q * 0.25f);
        __asm__ volatile("mtv %2, S700\n vcos.s S702, S700\n vsin.s S703, S700\n mfv %0, S702\n mfv %1, S703\n" : "=r"(c), "=r"(s) : "r"(q));
        float o = 1.0f - c, cx = y * z * o, cy = z * x * o, cz = x * y * o;
        m->right.x = 1.0f - (1.0f - x * x) * o, m->right.y = cz + z * s, m->right.z = cy - y * s;
        m->up.x = cz - z * s, m->up.y = 1.0f - (1.0f - y * y) * o, m->up.z = cx + x * s;
        m->at.x = cy + y * s, m->at.y = cx - x * s, m->at.z = 1.0f - (1.0f - z * z) * o;
    }
    m->pos.x = m->pos.y = m->pos.z = 0;
    if (base) {
        V3 *row[3] = { (V3 *)&m->right, (V3 *)&m->up, (V3 *)&m->at };
        for (int i = 0; i < 3; i++) {
            float x = row[i]->x, y = row[i]->y, z = row[i]->z;
            row[i]->x = x * base->right.x + y * base->up.x + z * base->at.x;
            row[i]->y = x * base->right.y + y * base->up.y + z * base->at.y;
            row[i]->z = x * base->right.z + y * base->up.z + z * base->at.z;
        }
        m->pos.x = base->pos.x, m->pos.y = base->pos.y, m->pos.z = base->pos.z;
    }
    m->right.x *= scale, m->right.y *= scale, m->right.z *= scale;
    m->up.x *= scale, m->up.y *= scale, m->up.z *= scale;
    m->at.x *= scale, m->at.y *= scale, m->at.z *= scale;
    m->pos.x = m->pos.x * scale + place[0], m->pos.y = m->pos.y * scale + place[1], m->pos.z = m->pos.z * scale + place[2];
}

/* 1: the object is in the batch (or off the screen); 0: the game draws it now. */
int p4_objp_add(unsigned colour, const float *axis, float turn, float degrees, const void *base, float scale, const float *place)
{
    objp.left--;
    if (objp.skip)
        return 1;
    Matrix *m = &objp.last;
    objp_matrix(m, (const V3 *)axis, turn, degrees, base, scale, place);
    float ball[4] = { m->pos.x, m->pos.y, m->pos.z, objp.radius * fabsf(scale) };
    if (!guard_sphere_world(0, ball, objp.near)) {
        if (guard_sphere_offscreen(0, ball, objp.near)) {
            objp_out++;
            objp.tail = 1, objp.colour = colour;
            return 1;
        }
        goto game;
    }
    int by_normal = objp.lights && !objp_white(colour);
    ObjpShape *shape = &objp.shape[by_normal];
    if (objp.v && objp.now != shape)
        objp_flush();
    if (!objp.v) {
        int room = objp.left + 1 < OBJP_BATCH ? objp.left + 1 : OBJP_BATCH;
        if (room < 1)
            room = 1;
        if (!(objp.v = fx_alloc(room * shape->corners)))
            goto game;
        objp.room = room, objp.now = shape;
    }
    Vertex3D *v = objp.v + objp.n * shape->corners;
    unsigned last_lit = 0, last = 0;
    for (int j = 0; j < shape->corners; j++, v++) {
        const ObjpCorner *c = &shape->c[j];
        const V3 *p = &c->p;
        if (by_normal) {
            if (!j || c->lit != last_lit || memcmp(&c->normal, &c[-1].normal, sizeof c->normal))
                last_lit = c->lit, last = objp_lit(colour, c, m);
        } else if (!j || c->lit != last_lit) {
            last_lit = c->lit;
            last = objp.lights ? (((colour >> 24) * (last_lit >> 24) + 127) / 255 << 24 | 0xffffff) : modulate_colour(last_lit, objp.modulate ? colour : 0xffffffff);
        }
        v->u = c->u, v->v = c->v, v->colour = last;
        v->x = p->x * m->right.x + p->y * m->up.x + p->z * m->at.x + m->pos.x;
        v->y = p->x * m->right.y + p->y * m->up.y + p->z * m->at.y + m->pos.y;
        v->z = p->x * m->right.z + p->y * m->up.z + p->z * m->at.z + m->pos.z;
    }
    objp.tail = 1, objp.colour = colour;
    if (++objp.n == objp.room)
        objp_flush();
    return 1;
game:
    objp_flush();
    objp_old++;
    objp.tail = 0;
    return 0;
}

/* After the objects: the clump is left as the last object leaves it. */
void p4_objp_end(void)
{
    if (!objp.on || objp.skip)
        return;
    objp_flush();
    if (objp.tail) {
        objp.material->colour = objp.colour;
        objp.last.flags = 0;
        RwFrameTransform(objp.frame, &objp.last, 0);
    }
    objp.on = 0;
}

void objp_report(void)
{
    if (objp_batches | objp_no | objp_out | objp_old)
        p4_log("objp %d: objects %u in %u batches, off the screen %u, by the game %u, refused draws %u (last why %u), lights %d white %d per 256 frames\n",
               p4_objp, objp_objects, objp_batches, objp_out, objp_old, objp_no, objp_why, objp.lights, objp.white);
    objp_objects = objp_batches = objp_out = objp_old = objp_no = 0;
}
