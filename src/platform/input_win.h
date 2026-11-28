#ifndef INPUT_WIN_H
#define INPUT_WIN_H
#include <windows.h>

void input_init(void);
void input_update(HWND window);   /* once per frame; reads keys only while the window has focus */

#endif
