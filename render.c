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

#include "render.h"

#include <math.h>

#include <GL/gl.h>
#include <GL/glu.h>

static void hsv_to_rgb(float hue, float saturation, float value,
                       float *red, float *green, float *blue)
{
  hue -= floorf(hue);

  float sector_pos = hue * 6.0f;
  int sector = (int)sector_pos;
  float fraction = sector_pos - (float)sector;
  float p = value * (1.0f - saturation);
  float q = value * (1.0f - saturation * fraction);
  float t = value * (1.0f - saturation * (1.0f - fraction));

  switch (sector % 6) {
  case 0:
    *red = value;
    *green = t;
    *blue = p;
    break;
  case 1:
    *red = q;
    *green = value;
    *blue = p;
    break;
  case 2:
    *red = p;
    *green = value;
    *blue = t;
    break;
  case 3:
    *red = p;
    *green = q;
    *blue = value;
    break;
  case 4:
    *red = t;
    *green = p;
    *blue = value;
    break;
  default:
    *red = value;
    *green = p;
    *blue = q;
    break;
  }
}

static float edge_boost(const hg_graph *graph, const hg_edge *edge)
{
  int age = graph->generation - edge->generation;

  if (age < 0)
    age = 0;

  return 0.55f + 0.45f * expf(-(float)age * 0.055f);
}

static float node_twinkle(double seconds, int index)
{
  return 0.72f + 0.28f *
         (float)sin(seconds * 1.9 + (double)index * 1.6180339887);
}

static float edge_length_falloff(const hg_graph *graph, const hg_edge *edge)
{
  float length2 = 0.0f;

  for (int p = 0; p < edge->arity; ++p) {
    for (int q = p + 1; q < edge->arity; ++q) {
      const hg_node *a = &graph->nodes[edge->node[p]];
      const hg_node *b = &graph->nodes[edge->node[q]];
      float dx = b->x - a->x;
      float dy = b->y - a->y;
      float dz = b->z - a->z;
      float distance2 = dx * dx + dy * dy + dz * dz;

      if (distance2 > length2)
        length2 = distance2;
    }
  }

  return 1.0f / (1.0f + 3.0f * length2);
}

static void pastel(float hue, float saturation, float whiten,
                   float *red, float *green, float *blue)
{
  hsv_to_rgb(hue, saturation, 1.0f, red, green, blue);
  *red = *red * (1.0f - whiten) + whiten;
  *green = *green * (1.0f - whiten) + whiten;
  *blue = *blue * (1.0f - whiten) + whiten;
}

static void draw_edge_pairs(const hg_graph *graph, float fade,
                            float alpha_from, float alpha_to)
{
  glBegin(GL_LINES);

  for (int i = 0; i < HG_MAX_EDGES; ++i) {
    const hg_edge *edge = &graph->edges[i];

    if (!edge->active)
      continue;

    // All hyperedges share one neutral tint so only the vertices carry
    // colour.
    const float red = 0.78f;
    const float green = 0.82f;
    const float blue = 0.90f;
    float boost = edge_boost(graph, edge) *
                  edge_length_falloff(graph, edge);
    float from_alpha = alpha_from * fade * boost;
    float to_alpha = alpha_to * fade * boost;
    int pairs = (edge->arity == 2) ? 1 : edge->arity;

    for (int p = 0; p < pairs; ++p) {
      int q = (p + 1) % edge->arity;
      const hg_node *from = &graph->nodes[edge->node[p]];
      const hg_node *to = &graph->nodes[edge->node[q]];

      glColor4f(red, green, blue, from_alpha);
      glVertex3f(from->x, from->y, from->z);
      glColor4f(red, green, blue, to_alpha);
      glVertex3f(to->x, to->y, to->z);
    }
  }

  glEnd();
}

static void graph_centroid(const hg_graph *graph, float *center_x,
                           float *center_y, float *center_z)
{
  if (graph->node_count <= 0) {
    *center_x = 0.0f;
    *center_y = 0.0f;
    *center_z = 0.0f;
    return;
  }

  float sum_x = 0.0f;
  float sum_y = 0.0f;
  float sum_z = 0.0f;

  for (int i = 0; i < graph->node_count; ++i) {
    sum_x += graph->nodes[i].x;
    sum_y += graph->nodes[i].y;
    sum_z += graph->nodes[i].z;
  }

  float scale = 1.0f / (float)graph->node_count;
  *center_x = sum_x * scale;
  *center_y = sum_y * scale;
  *center_z = sum_z * scale;
}

static float graph_max_radius(const hg_graph *graph, float center_x,
                              float center_y, float center_z)
{
  float radius2 = 0.0f;

  for (int i = 0; i < graph->node_count; ++i) {
    const hg_node *node = &graph->nodes[i];
    float dx = node->x - center_x;
    float dy = node->y - center_y;
    float dz = node->z - center_z;
    float distance2 = dx * dx + dy * dy + dz * dz;

    if (distance2 > radius2)
      radius2 = distance2;
  }

  return sqrtf(radius2);
}

static void draw_nodes(const hg_graph *graph, float fade, double seconds,
                       float size, float saturation, float whiten,
                       float alpha)
{
  glPointSize(size);
  glBegin(GL_POINTS);

  for (int i = 0; i < graph->node_count; ++i) {
    const hg_node *node = &graph->nodes[i];
    float red;
    float green;
    float blue;
    pastel(node->hue, saturation, whiten, &red, &green, &blue);
    float value = alpha * fade * node_twinkle(seconds, i);

    glColor4f(red, green, blue, value);
    glVertex3f(node->x, node->y, node->z);
  }

  glEnd();
}

static void draw_core_glow(float center_x, float center_y, float center_z,
                           float radius, float fade, int node_count)
{
  GLdouble model[16];
  GLdouble projection[16];
  GLint viewport[4];

  glGetDoublev(GL_MODELVIEW_MATRIX, model);
  glGetDoublev(GL_PROJECTION_MATRIX, projection);
  glGetIntegerv(GL_VIEWPORT, viewport);

  GLdouble screen_x;
  GLdouble screen_y;
  GLdouble screen_z;
  GLdouble edge_x;
  GLdouble edge_y;
  GLdouble edge_z;

  if (!gluProject(center_x, center_y, center_z, model, projection, viewport,
                  &screen_x, &screen_y, &screen_z))
    return;
  if (!gluProject(center_x + radius, center_y, center_z, model, projection,
                  viewport, &edge_x, &edge_y, &edge_z))
    return;

  float pixel_radius = (float)fabs(edge_x - screen_x);
  if (pixel_radius < 4.0f)
    pixel_radius = 4.0f;

  float density = (float)node_count / 420.0f;
  if (density > 1.0f)
    density = 1.0f;

  glMatrixMode(GL_PROJECTION);
  glPushMatrix();
  glLoadIdentity();
  glOrtho(0.0, (double)viewport[2], 0.0, (double)viewport[3], -1.0, 1.0);

  glMatrixMode(GL_MODELVIEW);
  glPushMatrix();
  glLoadIdentity();

  const float pi = 3.14159265358979323846f;

  glBegin(GL_TRIANGLE_FAN);
  glColor4f(1.0f, 0.96f, 0.86f, 0.12f * fade * density);
  glVertex2f((float)screen_x, (float)screen_y);
  for (int k = 0; k <= 32; ++k) {
    float angle = 2.0f * pi * (float)k / 32.0f;
    glColor4f(1.0f, 0.96f, 0.86f, 0.0f);
    glVertex2f((float)screen_x + cosf(angle) * pixel_radius,
               (float)screen_y + sinf(angle) * pixel_radius);
  }
  glEnd();

  glBegin(GL_TRIANGLE_FAN);
  glColor4f(0.72f, 0.72f, 1.0f, 0.050f * fade * density);
  glVertex2f((float)screen_x, (float)screen_y);
  for (int k = 0; k <= 32; ++k) {
    float angle = 2.0f * pi * (float)k / 32.0f;
    glColor4f(0.72f, 0.72f, 1.0f, 0.0f);
    glVertex2f((float)screen_x + cosf(angle) * pixel_radius * 1.7f,
               (float)screen_y + sinf(angle) * pixel_radius * 1.7f);
  }
  glEnd();

  glPopMatrix();

  glMatrixMode(GL_PROJECTION);
  glPopMatrix();

  glMatrixMode(GL_MODELVIEW);
}

void render_init(void)
{
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE);
  glEnable(GL_POINT_SMOOTH);
  glHint(GL_POINT_SMOOTH_HINT, GL_NICEST);
  glEnable(GL_LINE_SMOOTH);
  glHint(GL_LINE_SMOOTH_HINT, GL_NICEST);
  glShadeModel(GL_SMOOTH);
  glClearColor(0.004f, 0.005f, 0.009f, 1.0f);
}

void render_frame(const hg_graph *graph, int width, int height,
                  double seconds)
{
  if (width < 1)
    width = 1;
  if (height < 1)
    height = 1;

  glViewport(0, 0, width, height);
  glClear(GL_COLOR_BUFFER_BIT);

  if (graph->fade <= 0.002f)
    return;

  float aspect = (float)width / (float)height;
  glMatrixMode(GL_PROJECTION);
  glLoadIdentity();
  gluPerspective(42.0, (double)aspect, 0.1, 60.0);

  glMatrixMode(GL_MODELVIEW);
  glLoadIdentity();

  float center_x;
  float center_y;
  float center_z;
  graph_centroid(graph, &center_x, &center_y, &center_z);

  float cloud_radius = graph_max_radius(graph, center_x, center_y, center_z);
  float radius = cloud_radius * 2.50f + 0.22f +
                 0.06f * sinf((float)seconds * 0.087f);
  float angle = 0.35f;
  float elevation = 0.20f + 0.10f * sinf((float)seconds * 0.041f);
  float cos_elevation = cosf(elevation);

  gluLookAt(center_x + radius * cos_elevation * sinf(angle),
            center_y + radius * sinf(elevation),
            center_z + radius * cos_elevation * cosf(angle),
            center_x, center_y, center_z,
            0.0, 1.0, 0.0);

  // Slow horizontal spin of the whole model around its vertical axis.
  // Negative Y rotation reads clockwise when looking down at the cloud.
  double spin = fmod(seconds * 0.06, 2.0 * 3.14159265358979323846);
  float spin_degrees = -(float)spin * 57.2957795f;

  glTranslatef(center_x, center_y, center_z);
  glRotatef(spin_degrees, 0.0f, 1.0f, 0.0f);
  glTranslatef(-center_x, -center_y, -center_z);

  const float fade = graph->fade;

  glBegin(GL_TRIANGLES);
  for (int i = 0; i < HG_MAX_EDGES; ++i) {
    const hg_edge *edge = &graph->edges[i];

    if (!edge->active || edge->arity != 3)
      continue;

    // Hyperedges stay neutral; only the vertices are colour coded.
    float alpha = 0.075f * fade * edge_boost(graph, edge) *
                  edge_length_falloff(graph, edge);

    glColor4f(0.78f, 0.82f, 0.90f, alpha);

    for (int k = 0; k < 3; ++k) {
      const hg_node *node = &graph->nodes[edge->node[k]];
      glVertex3f(node->x, node->y, node->z);
    }
  }
  glEnd();

  glLineWidth(3.0f);
  draw_edge_pairs(graph, fade, 0.070f, 0.028f);
  glLineWidth(1.0f);
  draw_edge_pairs(graph, fade, 0.34f, 0.13f);

  float point_scale = (float)height / 800.0f;
  if (point_scale < 1.0f)
    point_scale = 1.0f;
  if (point_scale > 2.0f)
    point_scale = 2.0f;

  draw_nodes(graph, fade, seconds, 17.0f * point_scale, 0.95f, 0.04f, 0.022f);
  draw_nodes(graph, fade, seconds, 9.0f * point_scale, 0.88f, 0.10f, 0.070f);
  draw_nodes(graph, fade, seconds, 4.2f * point_scale, 0.55f, 0.42f, 0.42f);
  draw_nodes(graph, fade, seconds, 2.6f * point_scale, 0.08f, 0.92f, 0.85f);

  draw_core_glow(center_x, center_y, center_z, cloud_radius * 0.9f,
                 fade, graph->node_count);
}
