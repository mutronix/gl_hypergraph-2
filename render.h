#ifndef RENDER_H
#define RENDER_H

#include "hypergraph.h"

void render_init(void);
void render_frame(const hg_graph *graph, int width, int height,
                  double seconds);

#endif
