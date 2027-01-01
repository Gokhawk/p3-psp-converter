/* hyb_shape.c (2026-12-24): the triangles of a filled 2D shape (RenderWare's 2D toolkit: the place name shown after an area change and other
   animated captions; h_cutin.c H_Maestro_UpdateTask reads them in one frame). Retail 004b0b10 cuts a polygon at a convex corner and, for each
   other point, asks 004b0560 whether it lies in the corner's triangle, which makes the triangle's three edge normals again every time. PSP tests 30
   and 31: 40-70 ms of the 125-141 ms frames after an area change. The normals are made once per corner here, and a point that fails one edge is
   not tried on the others; the numbers and the comparisons are retail's (a NaN counts as inside, as there), so the triangles are the same. */
typedef struct { float x, y; } V2;
typedef struct Node { struct Node *next; int point; } Node;
typedef struct { int count; int *index; } Out;
typedef struct { int unused; Node *head; Out *out; int n; V2 *point; } Poly;
float RwV2dNormalize(V2 *out, const V2 *in);
Poly *p4r_004b08c0(Poly *poly, Node *from, Node *to); /* cuts the loop in two; returns the new one */
int p4r_004b0360(Poly *poly);                         /* frees */
Poly *__real_func_004b0b10(Poly *poly);
int p4_shape_fast = 1;

static V2 edge(const V2 *a, const V2 *b) /* the normal of a -> b */
{
    V2 n = { b->y - a->y, a->x - b->x };
    float len = __builtin_sqrtf(n.x * n.x + n.y * n.y);
    if (len <= 0) { /* two equal points: retail's also reports an error */
        RwV2dNormalize(&n, &n);
        return n;
    }
    float k = 1.0f / len;
    n.x *= k, n.y *= k;
    return n;
}
static inline float side(const V2 *a, const V2 *n, const V2 *p) { return (a->y - p->y) * n->y + (a->x - p->x) * n->x; }

/* The opening circles (camp/fade, if_area and if_time) are a frame with a hole: the outline runs to the hole and back along the same line. In 3 of
   the 53 outlines of the town map route the two lines cross, their ends are 0.05-0.25 units apart, and the cutter gives up there: 27 of 70 triangles,
   some of them over the hole (the same in double precision and with retail's code, so most likely on the PS2 too). Two long edges that run back along
   each other and cross get the same ends, for the cut only: the vertices keep their places. 0: retail's outline. */
int p4_shape_join = 1;
static float turn(const V2 *a, const V2 *b, const V2 *p) { return (b->x - a->x) * (p->y - a->y) - (b->y - a->y) * (p->x - a->x); }
static int close_to(const V2 *a, const V2 *b) { return __builtin_fabsf(a->x - b->x) < 1 && __builtin_fabsf(a->y - b->y) < 1; }
static void join_lines(Poly *poly)
{
    enum { LONG = 24 };
    Node *line[LONG];
    V2 *v = poly->point;
    int n = 0;
    Node *k = poly->head;
    do {
        V2 *a = &v[k->point], *b = &v[k->next->point];
        float dx = b->x - a->x, dy = b->y - a->y;
        if (dx * dx + dy * dy > 2500 && n < LONG)
            line[n++] = k;
        k = k->next;
    } while (k != poly->head);
    for (int i = 0; i < n; i++)
        for (int j = i + 1; j < n; j++) {
            V2 *a = &v[line[i]->point], *b = &v[line[i]->next->point], *c = &v[line[j]->point], *d = &v[line[j]->next->point];
            if (close_to(a, d) && close_to(b, c) && (turn(a, b, c) * turn(a, b, d) < 0 || turn(c, d, a) * turn(c, d, b) < 0))
                *c = *b, *d = *a;
        }
}

static Poly *shape_cut(Poly *poly);
Poly *__wrap_func_004b0b10(Poly *poly) /* the callers' entry: a whole outline */
{
    if (p4_shape_join && poly->n > 4)
        join_lines(poly);
    return p4_shape_fast ? shape_cut(poly) : __real_func_004b0b10(poly);
}
static Poly *shape_cut(Poly *poly)
{
    const V2 *v = poly->point;
    if (poly->n == 3) {
        Out *o = poly->out;
        Node *k = poly->head;
        o->index[o->count++] = k->point, k = k->next;
        o->index[o->count++] = k->point, k = k->next;
        o->index[o->count++] = k->point;
        return poly;
    }
    Node *a = poly->head, *b = a->next, *c = b->next, *corner = 0;
    do {
        V2 n = edge(&v[a->point], &v[b->point]);
        if (!(side(&v[a->point], &n, &v[c->point]) <= 0)) {
            poly->head = a, corner = b;
            break;
        }
        a = b, b = c, c = c->next;
    } while (a != poly->head);
    if (!corner)
        return poly;
    a = poly->head, b = a->next, c = b->next;
    const V2 *pa = &v[a->point], *pb = &v[b->point], *pc = &v[c->point];
    V2 ab = edge(pa, pb), bc = edge(pb, pc), ca = edge(pc, pa);
    Node *far = 0;
    float most = 0;
    for (Node *k = c->next; k != a; k = k->next) {
        const V2 *p = &v[k->point];
        if (side(pa, &ab, p) <= 0 || side(pb, &bc, p) <= 0)
            continue;
        float d = side(pc, &ca, p); /* also the distance from the cut that retail compares */
        if (!(d <= 0) && !(d <= most))
            most = d, far = k;
    }
    Poly *rest = far ? p4r_004b08c0(poly, corner, far) : p4r_004b08c0(poly, poly->head, poly->head->next->next);
    shape_cut(rest);
    shape_cut(poly);
    rest->point = 0; /* shared with poly */
    p4r_004b0360(rest);
    return poly;
}

/* A filled path's points go into the geometry as point - normal * inset (retail 004a6630, inset 0 for a fill). Where the outline turns straight back
   (a spike of 1 unit in the closing circle) the normal's length is 0 and retail divides by it: a finite number on the PS2, whose FPU has no
   infinity, and times 0 the point itself; here infinity * 0 = NaN, and every triangle at that vertex was gone: the open wedge in the circle (film of
   PSP test 37). Such a normal becomes 0. Same fault as rt2d_normal in rwsky.c. 004ac020 makes the outline's box just before its points are read. */
typedef struct { unsigned flags; float x, y; unsigned nx, ny; float length; } PathPoint;
typedef struct { void *points; int count; } Path; /* count -1: points is an RwSList */
PathPoint *p4r_004c2090(void *list);
int p4r_004c2120(void *list);
void *__real_func_004ac020(Path *path, float *box);
int p4_path_finite = 1;
void *__wrap_func_004ac020(Path *path, float *box)
{
    if (p4_path_finite) {
        PathPoint *p = path->count == -1 ? p4r_004c2090(path->points) : path->points;
        for (int n = path->count == -1 ? p4r_004c2120(path->points) : path->count; n > 0; n--, p++)
            if ((~p->nx & 0x7f800000) == 0 || (~p->ny & 0x7f800000) == 0) /* on the bits: infinity or NaN */
                p->nx = p->ny = 0;
    }
    return __real_func_004ac020(path, box);
}
