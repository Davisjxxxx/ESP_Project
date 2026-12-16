#include "turn.h"
#include <math.h>

int gravity_axis(const float g[3])
{
    int big = 0;
    for (int i = 1; i < 3; i++)
        if (fabsf(g[i]) > fabsf(g[big])) big = i;
    float rest = 0;
    for (int i = 0; i < 3; i++)
        if (i != big) rest += g[i] * g[i];
    // Within about 35 degrees of one axis, and not in free fall.
    if (fabsf(g[big]) < 0.6f || rest > 0.5f * g[big] * g[big]) return 0;
    return g[big] > 0 ? big + 1 : -(big + 1);
}

static float along(int axis, const float g[3]) { return axis > 0 ? g[axis - 1] : -g[-axis - 1]; }

int gravity_turn(mount_t m, const float g[3])
{
    if (!m.up || !m.right) return -1;
    const float up = along(m.up, g), right = along(m.right, g);
    const float a = fabsf(up), b = fabsf(right);
    if (a * a + b * b < 0.2f) return -1;          // closer than about 27 degrees to lying flat
    if (a < 1.4f * b && b < 1.4f * a) return -1;  // near a corner: do not flicker between two sides
    if (a > b) return up > 0 ? 0 : 2;
    return right < 0 ? 1 : 3;  // turned clockwise, the left edge is on top
}

int turner_update(turner_t *t, int seen, int64_t now_ms)
{
    if (seen < 0 || seen == t->turn) {
        t->next = t->turn;
    } else if (seen != t->next) {
        t->next = seen;
        t->since = now_ms;
    } else if (now_ms - t->since >= TURN_SETTLE_MS) {
        t->turn = seen;
    }
    return t->turn;
}
