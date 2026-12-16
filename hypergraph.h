#ifndef HYPERGRAPH_H
#define HYPERGRAPH_H

#include <stdint.h>

#define HG_MAX_NODES 3000
#define HG_MAX_EDGES 10000
#define HG_MAX_CAUSAL 16384

typedef struct {
  float x;
  float y;
  float z;
  float vx;
  float vy;
  float vz;
  float hue;
  int generation;
  int branch;
} hg_node;

typedef struct {
  int node[3];
  int arity;
  int generation;
  int branch;
  float hue;
  int serial;
  int parent[2];
  int active;
} hg_edge;

typedef struct {
  int parent_node;
  int child_node;
  int generation;
  int branch;
} hg_causal;

typedef enum {
  HG_PHASE_FADE_IN,
  HG_PHASE_GROW,
  HG_PHASE_HOLD,
  HG_PHASE_FADE_OUT
} hg_phase;

typedef struct {
  hg_node nodes[HG_MAX_NODES];
  hg_edge edges[HG_MAX_EDGES];
  hg_causal causal[HG_MAX_CAUSAL];

  int node_count;
  int edge_count;
  int free_edges[HG_MAX_EDGES];
  int free_count;

  int causal_head;
  int causal_count;

  int generation;
  int branch_count;
  int next_serial;
  int rule_index;

  float center_x;
  float center_y;
  float center_z;

  hg_phase phase;
  float phase_time;
  float fade;
  float rewrite_timer;

  uint32_t rng;
} hg_graph;

void hg_init(hg_graph *graph, uint32_t seed);
void hg_reset(hg_graph *graph, uint32_t seed);
void hg_update(hg_graph *graph, float dt);
int hg_rewrite(hg_graph *graph);

#endif
