/* hyb_strip.c (2026-12-24): the neighbours of each triangle, for RenderWare's strip maker (any mesh made at run time; the area names after a load
   are 39 of them in one frame). Retail 00496ad0 keeps all edges of a mesh in ONE list and walks it from the start for each edge of each triangle.
   PSP tests 30/31: up to 27 ms of a frame. A table of chains finds the same edge (the newest one that fits); retail's list is kept as it was. */
#include <stdlib.h>
#include <string.h>
typedef struct Edge { unsigned short from, to; unsigned char *tri, *other; struct Edge *next; } Edge;
Edge *__real_func_00496ad0(void *pool, Edge **list, unsigned from, unsigned to, int index, unsigned char **tris);
void *__real_func_00496cd0(unsigned n, void *pools, Edge **list, unsigned short *corner);
int p4_strip_fast = 1;
enum { CHAINS = 256, NONE = 0xffff };
typedef struct { Edge *e; unsigned short next; } Link;
static struct { Edge **list; unsigned used; unsigned short head[CHAINS]; Link link[]; } *table;

static unsigned chain(unsigned from, unsigned to) { return (from * 31 + to * 7) & (CHAINS - 1); }

Edge *__wrap_func_00496ad0(void *pool, Edge **list, unsigned from, unsigned to, int index, unsigned char **tris)
{
    if (!table || table->list != list)
        return __real_func_00496ad0(pool, list, from, to, index, tris);
    from &= 0xffff, to &= 0xffff;
    for (unsigned k = table->head[chain(to, from)]; k != NONE; k = table->link[k].next) { /* the neighbour runs the other way */
        Edge *e = table->link[k].e;
        if (e->to == from && e->from == to && !e->other) {
            e->tri[32]++, tris[index][32]++;
            e->other = tris[index];
            return e;
        }
    }
    Edge *none = 0, *e = __real_func_00496ad0(pool, &none, from, to, index, tris); /* makes the edge */
    e->next = *list, *list = e;
    unsigned c = chain(from, to), k = table->used++;
    table->link[k].e = e, table->link[k].next = table->head[c], table->head[c] = (unsigned short)k;
    return e;
}

void *__wrap_func_00496cd0(unsigned n, void *pools, Edge **list, unsigned short *corner)
{
    if (p4_strip_fast && !table && n >= 8 && n < 20000 && !*list && (table = malloc(sizeof *table + 3 * n * sizeof(Link)))) {
        table->list = list, table->used = 0;
        memset(table->head, 0xff, sizeof table->head);
    }
    void *r = __real_func_00496cd0(n, pools, list, corner);
    free(table), table = 0;
    return r;
}
