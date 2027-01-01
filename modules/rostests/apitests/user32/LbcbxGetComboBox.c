/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tests the undocumented LBCB_GETCOMBOBOX (0x1b4) message semantics:
 *              sent to a combo box's drop-down list box it returns the owning
 *              combo box handle; for a stand-alone list box it returns zero.
 *              oleacc resolves combo box hierarchy for accessibility trees with it.
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "precomp.h"

#define LBCB_GETCOMBOBOX 0x000001b4

static HWND g_ComboLBox;

static BOOL CALLBACK
FindComboLBoxProc(HWND hwnd, LPARAM lParam)
{
    WCHAR ClassName[32];

    if (!GetClassNameW(hwnd, ClassName, ARRAYSIZE(ClassName)))
        return TRUE;
    if (wcscmp(ClassName, L"ComboLBox") == 0)
    {
        g_ComboLBox = hwnd;
        return FALSE;
    }
    return TRUE;
}

static HWND
FindComboListBox(HWND Combo)
{
    COMBOBOXINFO Info;

    ZeroMemory(&Info, sizeof(Info));
    Info.cbSize = sizeof(Info);
    if (GetComboBoxInfo(Combo, &Info) && Info.hwndList)
        return Info.hwndList;

    /* Fallback: the drop-down list lives in a top-level ComboLBox window */
    g_ComboLBox = NULL;
    EnumWindows(FindComboLBoxProc, 0);
    return g_ComboLBox;
}

START_TEST(LbcbxGetComboBox)
{
    WNDCLASSW Class = { 0 };
    HWND Window, Combo, Standalone, ListBox;
    LRESULT Result;

    Class.lpfnWndProc = DefWindowProcW;
    Class.hInstance = GetModuleHandleW(NULL);
    Class.lpszClassName = L"LbcbxGetComboBoxClass";
    Class.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    if (!RegisterClassW(&Class))
    {
        skip("RegisterClassW failed\n");
        return;
    }

    Window = CreateWindowW(Class.lpszClassName, L"LbcbxGetComboBox",
                           WS_OVERLAPPEDWINDOW, 100, 100, 400, 300,
                           NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(Window != NULL, "CreateWindowW failed\n");
    if (!Window)
        return;

    Combo = CreateWindowW(L"COMBOBOX", NULL,
                          WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST,
                          10, 10, 200, 200, Window, NULL, GetModuleHandleW(NULL), NULL);
    ok(Combo != NULL, "combobox creation failed\n");

    Standalone = CreateWindowW(L"LISTBOX", NULL,
                               WS_CHILD | WS_VISIBLE,
                               10, 120, 200, 120, Window, NULL, GetModuleHandleW(NULL), NULL);
    ok(Standalone != NULL, "listbox creation failed\n");

    if (Combo)
    {
        ListBox = FindComboListBox(Combo);
        trace("combo %p listbox %p\n", Combo, ListBox);
        ok(ListBox != NULL, "no combo list box window found\n");
        if (ListBox)
        {
            SetLastError(0xdeadbeef);
            Result = SendMessageW(ListBox, LBCB_GETCOMBOBOX, 0, 0);
            trace("LBCB_GETCOMBOBOX on combo list: %ld, error %lu\n",
                  (long)Result, GetLastError());
            ok(Result == (LRESULT)Combo,
               "LBCB_GETCOMBOBOX returned %ld, expected combo handle %ld\n",
               (long)Result, (long)(LONG_PTR)Combo);
        }
    }

    if (Standalone)
    {
        SetLastError(0xdeadbeef);
        Result = SendMessageW(Standalone, LBCB_GETCOMBOBOX, 0, 0);
        trace("LBCB_GETCOMBOBOX on standalone listbox: %ld, error %lu\n",
              (long)Result, GetLastError());
        ok(Result == 0,
           "LBCB_GETCOMBOBOX on standalone listbox returned %ld, expected 0\n", (long)Result);
    }

    DestroyWindow(Window);
}
