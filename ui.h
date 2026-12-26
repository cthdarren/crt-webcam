/* Slider panel for --demo-mode. Drawn by the CPU, but only when something changes. */
#ifndef UI_H_
#define UI_H_
#include <SDL.h>
#include <stdint.h>

/* Layout units: the video sits at 0,0 with the panel to its right. */
enum { VIDEO_W = 960, UI_W = 320, UI_H = 720 };

typedef struct { int sel, dragging; } Ui;

/* Returns 1 if it changed a parameter or the selection. */
int ui_event(Ui *ui, const SDL_Event *e, float *p);
void ui_draw(const Ui *ui, uint32_t *px, int pitch, const float *p, unsigned fx);
#endif
