/*
 * Copyright (C) 2026 Vitaliy Lisinin <mutronix.cpp@gmail.com>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://gnu.org>.
 */

#include "hypergraph.h"

#include <math.h>
#include <string.h>

#define HG_REWRITE_INTERVAL 0.3f
#define HG_FADE_IN_TIME 1.2f
#define HG_FADE_OUT_TIME 2.6f
#define HG_HOLD_TIME 10.0f

#define HG_REPULSION 0.0018f
#define HG_REPULSION_SOFT 0.0006f
#define HG_REPULSION_CUTOFF 0.1296f
#define HG_SPRING 1.8f
#define HG_REST_LENGTH 0.130f
#define HG_CENTER 1.40f
#define HG_JITTER 0.10f
#define HG_DAMPING 2.6f
#define HG_MAX_SPEED 1.2f
#define HG_MAX_RADIUS 2.6f

#define HG_GRID_CELL 0.36f
#define HG_GRID_DIM 24
#define HG_GRID_CELLS (HG_GRID_DIM * HG_GRID_DIM * HG_GRID_DIM)
#define HG_GRID_ORIGIN (-0.5f * HG_GRID_CELL * (float)HG_GRID_DIM)

static int hg_grid_head[HG_GRID_CELLS];
static int hg_grid_next[HG_MAX_NODES];

typedef enum {
  HG_X,
  HG_Y,
  HG_Z,
  HG_W
} hg_var;

typedef struct {
  int arity;
  hg_var var[3];
} hg_pattern;

typedef struct {
  hg_pattern lhs[2];
  int lhs_count;
  hg_pattern rhs[6];
  int rhs_count;
} hg_rule;

static const hg_rule hg_rules[] = {
  {
    { { 2, { HG_X, HG_Y } }, { 2, { HG_X, HG_Z } } },
    2,
    {
      { 2, { HG_X, HG_Z } },
      { 2, { HG_X, HG_W } },
      { 2, { HG_Y, HG_W } },
      { 2, { HG_Z, HG_W } }
    },
    4
  },
  {
    { { 2, { HG_X, HG_Y } }, { 2, { HG_X, HG_Z } } },
    2,
    {
      { 2, { HG_X, HG_Z } },
      { 3, { HG_X, HG_Y, HG_W } },
      { 2, { HG_X, HG_W } },
      { 2, { HG_Y, HG_W } },
      { 2, { HG_Z, HG_W } }
    },
    5
  },
  {
    { { 2, { HG_X, HG_Y } }, { 2, { HG_X, HG_Z } } },
    2,
    {
      { 2, { HG_X, HG_Z } },
      { 3, { HG_X, HG_Y, HG_Z } },
      { 2, { HG_X, HG_W } },
      { 2, { HG_Y, HG_W } },
      { 2, { HG_Z, HG_W } }
    },
    5
  }
};

#define HG_RULE_COUNT ((int)(sizeof(hg_rules) / sizeof(hg_rules[0])))

static uint32_t hg_rng_next(hg_graph *graph)
{
  uint32_t value = graph->rng;
  value ^= value << 13;
  value ^= value >> 17;
  value ^= value << 5;
  graph->rng = value ? value : 0x9e3779b9u;
  return graph->rng;
}

static float hg_rand(hg_graph *graph)
{
  return (float)(hg_rng_next(graph) >> 8) * (1.0f / 16777216.0f);
}

static float hg_rand_sym(hg_graph *graph)
{
  return hg_rand(graph) * 2.0f - 1.0f;
}

static float hg_noise(uint32_t *state)
{
  uint32_t value = *state;
  value ^= value << 13;
  value ^= value >> 17;
  value ^= value << 5;
  *state = value ? value : 0x9e3779b9u;
  return (float)(value >> 8) * (1.0f / 8388608.0f) - 1.0f;
}

static float hg_wrap_hue(float hue)
{
  hue -= floorf(hue);
  if (hue < 0.0f)
    hue += 1.0f;
  return hue;
}

static int hg_add_node(hg_graph *graph, float x, float y, float z,
                       float hue, int generation, int branch)
{
  if (graph->node_count >= HG_MAX_NODES)
    return -1;

  int id = graph->node_count++;
  hg_node *node = &graph->nodes[id];
  node->x = x;
  node->y = y;
  node->z = z;
  node->vx = 0.0f;
  node->vy = 0.0f;
  node->vz = 0.0f;
  node->hue = hue;
  node->generation = generation;
  node->branch = branch;
  return id;
}

static int hg_add_edge_raw(hg_graph *graph, int n0, int n1, int n2, int arity,
                           float hue, int generation, int branch,
                           int parent0, int parent1)
{
  if (graph->free_count <= 0 || arity < 2 || arity > 3)
    return -1;

  int id = graph->free_edges[--graph->free_count];
  hg_edge *edge = &graph->edges[id];
  edge->node[0] = n0;
  edge->node[1] = n1;
  edge->node[2] = (arity == 3) ? n2 : -1;
  edge->arity = arity;
  edge->generation = generation;
  edge->branch = branch;
  edge->hue = hue;
  edge->serial = graph->next_serial++;
  edge->parent[0] = parent0;
  edge->parent[1] = parent1;
  edge->active = 1;
  graph->edge_count++;
  return id;
}

static int hg_add_edge_pattern(hg_graph *graph, const hg_pattern *pattern,
                               int x, int y, int z, int w,
                               float hue, int generation, int branch,
                               int parent0, int parent1)
{
  int nodes[3] = { 0, 0, 0 };

  for (int k = 0; k < pattern->arity; ++k) {
    switch (pattern->var[k]) {
    case HG_X:
      nodes[k] = x;
      break;
    case HG_Y:
      nodes[k] = y;
      break;
    case HG_Z:
      nodes[k] = z;
      break;
    case HG_W:
      nodes[k] = w;
      break;
    }
  }

  return hg_add_edge_raw(graph, nodes[0], nodes[1], nodes[2],
                         pattern->arity, hue, generation, branch,
                         parent0, parent1);
}

static void hg_remove_edge(hg_graph *graph, int id)
{
  hg_edge *edge = &graph->edges[id];

  if (!edge->active)
    return;

  edge->active = 0;
  if (graph->free_count < HG_MAX_EDGES)
    graph->free_edges[graph->free_count++] = id;
  if (graph->edge_count > 0)
    graph->edge_count--;
}

static void hg_add_causal(hg_graph *graph, int parent, int child,
                          int generation, int branch)
{
  hg_causal *link = &graph->causal[graph->causal_head];
  link->parent_node = parent;
  link->child_node = child;
  link->generation = generation;
  link->branch = branch;
  graph->causal_head = (graph->causal_head + 1) % HG_MAX_CAUSAL;
  if (graph->causal_count < HG_MAX_CAUSAL)
    graph->causal_count++;
}

static int hg_pick_rule(hg_graph *graph)
{
  int roll = (int)(hg_rng_next(graph) % 100u);

  if (roll < 58)
    return 0;
  if (roll < 80)
    return 1;
  return 2;
}

static int hg_edge_uses_w(const hg_pattern *pattern)
{
  for (int k = 0; k < pattern->arity; ++k) {
    if (pattern->var[k] == HG_W)
      return 1;
  }
  return 0;
}

int hg_rewrite(hg_graph *graph)
{
  if (graph->node_count >= HG_MAX_NODES)
    return 0;

  int rule_index = hg_pick_rule(graph);
  const hg_rule *rule = &hg_rules[rule_index];
  const hg_pattern *lhs_a = &rule->lhs[0];
  const hg_pattern *lhs_b = &rule->lhs[1];

  // The matcher below is specialised for the shared left-hand side
  // {{X, Y}, {X, Z}}; reject any rule table entry that does not match it.
  if (rule->lhs_count != 2 ||
      lhs_a->arity != 2 || lhs_a->var[0] != HG_X || lhs_a->var[1] != HG_Y ||
      lhs_b->arity != 2 || lhs_b->var[0] != HG_X || lhs_b->var[1] != HG_Z)
    return 0;

  int e1 = -1;
  int e2 = -1;
  int x = -1;
  int y = -1;
  int z = -1;
  int first[HG_MAX_NODES];
  int cand_e1[8];
  int cand_e2[8];
  int cand_x[8];
  int cand_y[8];
  int cand_z[8];

  memset(first, 0xff, sizeof(first));

  int start = (int)(hg_rng_next(graph) % HG_MAX_EDGES);
  int matches = 0;

  for (int k = 0; k < HG_MAX_EDGES && matches < 8; ++k) {
    int i = (start + k) % HG_MAX_EDGES;
    const hg_edge *a = &graph->edges[i];

    if (!a->active || a->arity != 2)
      continue;

    int ax = a->node[0];
    int ay = a->node[1];

    if (first[ax] < 0) {
      first[ax] = i;
      continue;
    }

    int j = first[ax];

    if (graph->edges[j].node[1] == ay)
      continue;

    cand_e1[matches] = j;
    cand_e2[matches] = i;
    cand_x[matches] = ax;
    cand_y[matches] = graph->edges[j].node[1];
    cand_z[matches] = ay;
    matches++;
  }

  if (matches == 0)
    return 0;

  int pick = (int)(hg_rng_next(graph) % (uint32_t)matches);

  // Bias a few of the candidate matches towards the cloud interior so the
  // volume keeps filling instead of only extending the outer frontier.
  for (int trial = 0; trial < 3; ++trial) {
    int index = (int)(hg_rng_next(graph) % (uint32_t)matches);
    int node = cand_x[index];
    float dx = graph->nodes[node].x - graph->center_x;
    float dy = graph->nodes[node].y - graph->center_y;
    float dz = graph->nodes[node].z - graph->center_z;
    int best_node = cand_x[pick];
    float best_dx = graph->nodes[best_node].x - graph->center_x;
    float best_dy = graph->nodes[best_node].y - graph->center_y;
    float best_dz = graph->nodes[best_node].z - graph->center_z;

    if (dx * dx + dy * dy + dz * dz <
        best_dx * best_dx + best_dy * best_dy + best_dz * best_dz)
      pick = index;
  }

  e1 = cand_e1[pick];
  e2 = cand_e2[pick];
  x = cand_x[pick];
  y = cand_y[pick];
  z = cand_z[pick];

  if (graph->free_count + 2 < rule->rhs_count)
    return 0;

  const hg_edge *a = &graph->edges[e1];
  const hg_edge *b = &graph->edges[e2];
  int parent0 = a->serial;
  int parent1 = b->serial;
  float preserved_hue = b->hue;
  int preserved_generation = b->generation;
  int preserved_branch = b->branch;

  int generation = ++graph->generation;
  int branch = ++graph->branch_count;

  // Each rewrite opens a new branch.  The hue follows the parent lineage so
  // spatially adjacent structure shares a tint, while a golden-ratio step
  // keeps the whole cloud covering the full rainbow.
  float hue = hg_wrap_hue(0.60f * graph->nodes[x].hue +
                          0.40f * ((float)branch * 0.3819660113f +
                                   (float)rule_index * 0.07f) +
                          hg_rand_sym(graph) * 0.025f);

  const hg_node *nx = &graph->nodes[x];
  const hg_node *ny = &graph->nodes[y];
  const hg_node *nz = &graph->nodes[z];
  float px = 0.55f * nx->x + 0.225f * ny->x + 0.225f * nz->x +
             hg_rand_sym(graph) * 0.045f;
  float py = 0.55f * nx->y + 0.225f * ny->y + 0.225f * nz->y +
             hg_rand_sym(graph) * 0.045f;
  float pz = 0.55f * nx->z + 0.225f * ny->z + 0.225f * nz->z +
             hg_rand_sym(graph) * 0.045f;

  hg_remove_edge(graph, e1);
  hg_remove_edge(graph, e2);

  int w = hg_add_node(graph, px, py, pz, hue, generation, branch);
  if (w < 0)
    return 0;

  hg_add_causal(graph, x, w, generation, branch);
  hg_add_causal(graph, y, w, generation, branch);
  hg_add_causal(graph, z, w, generation, branch);

  for (int r = 0; r < rule->rhs_count; ++r) {
    const hg_pattern *pattern = &rule->rhs[r];
    int fresh = hg_edge_uses_w(pattern);

    hg_add_edge_pattern(graph, pattern, x, y, z, w,
                        fresh ? hue : preserved_hue,
                        fresh ? generation : preserved_generation,
                        fresh ? branch : preserved_branch,
                        parent0, parent1);
  }

  return 1;
}

static void hg_grow(hg_graph *graph, float dt)
{
  if (graph->node_count >= HG_MAX_NODES)
    return;

  graph->rewrite_timer += dt;

  int budget = 32;
  while (graph->rewrite_timer >= HG_REWRITE_INTERVAL && budget-- > 0) {
    graph->rewrite_timer -= HG_REWRITE_INTERVAL;
    if (!hg_rewrite(graph)) {
      graph->rewrite_timer = 0.0f;
      graph->phase = HG_PHASE_HOLD;
      graph->phase_time = 0.0f;
      break;
    }
    if (graph->node_count >= HG_MAX_NODES)
      break;
  }
}

static int hg_grid_clamp(int value)
{
  if (value < 0)
    return 0;
  if (value >= HG_GRID_DIM)
    return HG_GRID_DIM - 1;
  return value;
}

static void hg_cell_coords(float x, float y, float z,
                           int *cx, int *cy, int *cz)
{
  *cx = hg_grid_clamp((int)floorf((x - HG_GRID_ORIGIN) / HG_GRID_CELL));
  *cy = hg_grid_clamp((int)floorf((y - HG_GRID_ORIGIN) / HG_GRID_CELL));
  *cz = hg_grid_clamp((int)floorf((z - HG_GRID_ORIGIN) / HG_GRID_CELL));
}

static void hg_layout(hg_graph *graph, float dt)
{
  const int count = graph->node_count;

  if (count <= 0 || dt <= 0.0f)
    return;

  float force_x[HG_MAX_NODES];
  float force_y[HG_MAX_NODES];
  float force_z[HG_MAX_NODES];
  uint32_t noise = graph->rng ^ 0x5bf03635u;

  for (int i = 0; i < count; ++i) {
    force_x[i] = 0.0f;
    force_y[i] = 0.0f;
    force_z[i] = 0.0f;
  }

  graph->center_x = 0.0f;
  graph->center_y = 0.0f;
  graph->center_z = 0.0f;

  for (int i = 0; i < count; ++i) {
    graph->center_x += graph->nodes[i].x;
    graph->center_y += graph->nodes[i].y;
    graph->center_z += graph->nodes[i].z;
  }

  float center_scale = 1.0f / (float)count;
  graph->center_x *= center_scale;
  graph->center_y *= center_scale;
  graph->center_z *= center_scale;

  for (int c = 0; c < HG_GRID_CELLS; ++c)
    hg_grid_head[c] = -1;

  for (int i = 0; i < count; ++i) {
    const hg_node *node = &graph->nodes[i];
    int cx;
    int cy;
    int cz;

    hg_cell_coords(node->x, node->y, node->z, &cx, &cy, &cz);
    int cell = (cz * HG_GRID_DIM + cy) * HG_GRID_DIM + cx;
    hg_grid_next[i] = hg_grid_head[cell];
    hg_grid_head[cell] = i;
  }

  for (int i = 0; i < count; ++i) {
    const hg_node *a = &graph->nodes[i];
    int cx;
    int cy;
    int cz;

    hg_cell_coords(a->x, a->y, a->z, &cx, &cy, &cz);

    for (int oz = -1; oz <= 1; ++oz) {
      int gz = cz + oz;

      if (gz < 0 || gz >= HG_GRID_DIM)
        continue;

      for (int oy = -1; oy <= 1; ++oy) {
        int gy = cy + oy;

        if (gy < 0 || gy >= HG_GRID_DIM)
          continue;

        for (int ox = -1; ox <= 1; ++ox) {
          int gx = cx + ox;

          if (gx < 0 || gx >= HG_GRID_DIM)
            continue;

          int cell = (gz * HG_GRID_DIM + gy) * HG_GRID_DIM + gx;

          for (int j = hg_grid_head[cell]; j >= 0; j = hg_grid_next[j]) {
            if (j <= i)
              continue;

            const hg_node *b = &graph->nodes[j];
            float dx = b->x - a->x;
            float dy = b->y - a->y;
            float dz = b->z - a->z;
            float dist2 = dx * dx + dy * dy + dz * dz;

            if (dist2 > HG_REPULSION_CUTOFF)
              continue;

            if (dist2 < 1e-9f) {
              dx = 1e-4f * (float)(i - j);
              dy = 1e-4f * (float)((i * 3 + j) % 7 - 3);
              dz = 1e-4f;
              dist2 = dx * dx + dy * dy + dz * dz;
            }

            float scale = HG_REPULSION / (dist2 + HG_REPULSION_SOFT);
            force_x[i] -= dx * scale;
            force_y[i] -= dy * scale;
            force_z[i] -= dz * scale;
            force_x[j] += dx * scale;
            force_y[j] += dy * scale;
            force_z[j] += dz * scale;
          }
        }
      }
    }
  }

  for (int e = 0; e < HG_MAX_EDGES; ++e) {
    const hg_edge *edge = &graph->edges[e];

    if (!edge->active)
      continue;

    for (int p = 0; p < edge->arity; ++p) {
      int i = edge->node[p];

      for (int q = p + 1; q < edge->arity; ++q) {
        int j = edge->node[q];

        if (i == j)
          continue;

        float dx = graph->nodes[j].x - graph->nodes[i].x;
        float dy = graph->nodes[j].y - graph->nodes[i].y;
        float dz = graph->nodes[j].z - graph->nodes[i].z;
        float dist = sqrtf(dx * dx + dy * dy + dz * dz) + 1e-6f;
        float stretch = dist - HG_REST_LENGTH;

        if (dist > 0.45f)
          stretch += 1.2f * (dist - 0.45f);

        float scale = HG_SPRING * stretch / dist;

        force_x[i] += dx * scale;
        force_y[i] += dy * scale;
        force_z[i] += dz * scale;
        force_x[j] -= dx * scale;
        force_y[j] -= dy * scale;
        force_z[j] -= dz * scale;
      }
    }
  }

  for (int i = 0; i < count; ++i) {
    const hg_node *node = &graph->nodes[i];
    float dist2 = node->x * node->x + node->y * node->y + node->z * node->z;
    float scale = HG_CENTER * (0.35f + 0.65f * sqrtf(dist2));

    force_x[i] -= node->x * scale;
    force_y[i] -= node->y * scale;
    force_z[i] -= node->z * scale;

    force_x[i] += hg_noise(&noise) * HG_JITTER;
    force_y[i] += hg_noise(&noise) * HG_JITTER;
    force_z[i] += hg_noise(&noise) * HG_JITTER;
  }

  const float damping = expf(-HG_DAMPING * dt);

  for (int i = 0; i < count; ++i) {
    hg_node *node = &graph->nodes[i];
    float vx = (node->vx + force_x[i] * dt) * damping;
    float vy = (node->vy + force_y[i] * dt) * damping;
    float vz = (node->vz + force_z[i] * dt) * damping;
    float speed2 = vx * vx + vy * vy + vz * vz;

    if (speed2 > HG_MAX_SPEED * HG_MAX_SPEED) {
      float scale = HG_MAX_SPEED / sqrtf(speed2);
      vx *= scale;
      vy *= scale;
      vz *= scale;
    }

    node->vx = vx;
    node->vy = vy;
    node->vz = vz;
    node->x += vx * dt;
    node->y += vy * dt;
    node->z += vz * dt;

    if (!isfinite(node->x) || !isfinite(node->y) || !isfinite(node->z)) {
      node->x = 0.0f;
      node->y = 0.0f;
      node->z = 0.0f;
      node->vx = 0.0f;
      node->vy = 0.0f;
      node->vz = 0.0f;
      continue;
    }

    float radius2 = node->x * node->x + node->y * node->y +
                    node->z * node->z;
    if (radius2 > HG_MAX_RADIUS * HG_MAX_RADIUS) {
      float scale = HG_MAX_RADIUS / sqrtf(radius2);
      node->x *= scale;
      node->y *= scale;
      node->z *= scale;
    }
  }
}

void hg_reset(hg_graph *graph, uint32_t seed)
{
  graph->rng = seed ? seed : 0x9e3779b9u;
  graph->node_count = 0;
  graph->edge_count = 0;
  graph->free_count = HG_MAX_EDGES;

  for (int i = 0; i < HG_MAX_EDGES; ++i)
    graph->free_edges[i] = i;

  graph->causal_head = 0;
  graph->causal_count = 0;
  graph->generation = 0;
  graph->branch_count = 0;
  graph->next_serial = 1;

  graph->phase = HG_PHASE_FADE_IN;
  graph->phase_time = 0.0f;
  graph->fade = 0.0f;
  graph->rewrite_timer = 0.0f;
  graph->center_x = 0.0f;
  graph->center_y = 0.0f;
  graph->center_z = 0.0f;

  float base = hg_rand(graph);
  int center = hg_add_node(graph, 0.0f, 0.0f, 0.0f, base, 0, 0);
  int ring[4];

  for (int k = 0; k < 4; ++k) {
    float ux = hg_rand_sym(graph);
    float uy = hg_rand_sym(graph);
    float uz = hg_rand_sym(graph);
    float length = sqrtf(ux * ux + uy * uy + uz * uz);

    if (length < 0.05f) {
      ux = 0.3f;
      uy = 0.5f;
      uz = 0.7f;
      length = sqrtf(ux * ux + uy * uy + uz * uz);
    }

    float radius = 0.30f + 0.06f * hg_rand(graph);
    float hue = hg_wrap_hue(base + 0.18f + 0.16f * (float)k +
                            hg_rand_sym(graph) * 0.03f);
    ring[k] = hg_add_node(graph, ux / length * radius,
                          uy / length * radius, uz / length * radius,
                          hue, 0, 0);

    if (ring[k] >= 0)
      hg_add_edge_raw(graph, center, ring[k], -1, 2, hue, 0, 0, 0, 0);
  }

  for (int k = 0; k < 4; ++k) {
    int a = ring[k];
    int b = ring[(k + 1) % 4];
    int c = ring[(k + 2) % 4];

    if (a >= 0 && b >= 0 && c >= 0) {
      hg_add_edge_raw(graph, a, b, c, 3,
                      hg_wrap_hue(base + 0.30f + 0.22f * (float)k),
                      0, 0, 0, 0);
    }
  }
}

void hg_init(hg_graph *graph, uint32_t seed)
{
  graph->rule_index = 0;
  hg_reset(graph, seed);
}

void hg_update(hg_graph *graph, float dt)
{
  if (!(dt > 0.0f))
    dt = 0.0f;
  if (dt > 0.05f)
    dt = 0.05f;

  graph->phase_time += dt;

  switch (graph->phase) {
  case HG_PHASE_FADE_IN:
    graph->fade = graph->phase_time / HG_FADE_IN_TIME;
    if (graph->fade > 1.0f)
      graph->fade = 1.0f;
    if (graph->phase_time >= HG_FADE_IN_TIME) {
      graph->phase = HG_PHASE_GROW;
      graph->phase_time = 0.0f;
      graph->fade = 1.0f;
    }
    hg_grow(graph, dt);
    break;

  case HG_PHASE_GROW:
    graph->fade = 1.0f;
    hg_grow(graph, dt);
    if (graph->node_count >= HG_MAX_NODES) {
      graph->phase = HG_PHASE_HOLD;
      graph->phase_time = 0.0f;
    }
    break;

  case HG_PHASE_HOLD:
    graph->fade = 1.0f;
    if (graph->phase_time >= HG_HOLD_TIME) {
      graph->phase = HG_PHASE_FADE_OUT;
      graph->phase_time = 0.0f;
    }
    break;

  case HG_PHASE_FADE_OUT:
    graph->fade = 1.0f - graph->phase_time / HG_FADE_OUT_TIME;
    if (graph->fade <= 0.0f) {
      graph->fade = 0.0f;
      graph->rule_index = (graph->rule_index + 1) % HG_RULE_COUNT;
      uint32_t seed = hg_rng_next(graph);
      hg_reset(graph, seed);
    }
    break;
  }

  hg_layout(graph, dt);
}
