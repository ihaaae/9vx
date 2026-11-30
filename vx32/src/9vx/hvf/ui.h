#ifndef NINEVX_UI_H
#define NINEVX_UI_H

#include <stdint.h>

/*
 * Native Cocoa window.  AppKit owns the main thread;
 * the kernel exchanges copied pixels and events with it.
 */
enum {
	UiMouse = 1,
	UiKey,
	UiClose,
	UiResize,
};

typedef struct UiEvent UiEvent;
struct UiEvent
{
	int	kind;
	int	x;
	int	y;
	int	buttons;
	uint32_t	rune;
	uint32_t	msec;	/* Optional native mouse timestamp for IME focus acknowledgement. */
};

extern int	uienabled;
extern int	uiinitialscale; /* Immutable once the kernel thread starts. */

int	uimain(int, char**, int (*)(int, char**));
int	uibundlemain(int (*)(int, char**));
int	uieventfd(void);
int	uievent(UiEvent*);
void	uishutdownerror(const char*);
void	uipresent(const void*, int, int, int);
void	uicursor(const unsigned char*, const unsigned char*, int, int);
void	uiwarp(int, int);
char*	uisnarf(void);
void	uiputsnarf(const char*);

#endif
