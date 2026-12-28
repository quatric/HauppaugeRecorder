/* The "Picture Position" menu and keys of the Windows GUIs; see picshift.h. */
#ifndef PICSHIFT_WIN_H
#define PICSHIFT_WIN_H

#include <windows.h>
#include "picshift.h"

/* Adds the submenu; its commands are base + a PICSHIFT_* direction. */
static inline void picshift_add_menu(HMENU parent, UINT base)
{
    HMENU sub = CreatePopupMenu();
    AppendMenu(sub, MF_STRING, base + PICSHIFT_UP, TEXT("Move &Up\tCtrl+Shift+Up"));
    AppendMenu(sub, MF_STRING, base + PICSHIFT_DOWN, TEXT("Move &Down\tCtrl+Shift+Down"));
    AppendMenu(sub, MF_STRING, base + PICSHIFT_LEFT, TEXT("Move &Left\tCtrl+Shift+Left"));
    AppendMenu(sub, MF_STRING, base + PICSHIFT_RIGHT, TEXT("Move &Right\tCtrl+Shift+Right"));
    AppendMenuW(sub, MF_SEPARATOR, 0, NULL);
    AppendMenu(sub, MF_STRING, base + PICSHIFT_CENTRE, TEXT("&Center Picture\tCtrl+0"));
    AppendMenu(parent, MF_POPUP, (UINT_PTR)sub, TEXT("Picture P&osition"));
}

#define PICSHIFT_ACCELS(base)                                                                                          \
    {FCONTROL | FSHIFT | FVIRTKEY, VK_UP, (base) + PICSHIFT_UP},                                                       \
        {FCONTROL | FSHIFT | FVIRTKEY, VK_DOWN, (base) + PICSHIFT_DOWN},                                               \
        {FCONTROL | FSHIFT | FVIRTKEY, VK_LEFT, (base) + PICSHIFT_LEFT},                                               \
        {FCONTROL | FSHIFT | FVIRTKEY, VK_RIGHT, (base) + PICSHIFT_RIGHT},                                             \
    {                                                                                                                  \
        FCONTROL | FVIRTKEY, '0', (base) + PICSHIFT_CENTRE                                                             \
    }

#endif
