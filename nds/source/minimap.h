#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "ui.h"

void minimap_init(AppState *st);
void minimap_update(AppState *st);
void minimap_render(const AppState *st, uint16_t *fb);
void minimap_zoom_in(AppState *st);
void minimap_zoom_out(AppState *st);
