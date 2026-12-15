#pragma once

#if defined(KISAK_NX) && defined(KISAK_SP)
struct itemDef_s;
struct menuDef_t;
struct UiContext;

bool ZMSaverUi_IsHiddenHighlight(const itemDef_s *item, const char **outChoiceName);
bool ZMSaverUi_IsCustomSettingsPage(const menuDef_t *menu);
bool ZMSaverUi_IsCustomSettingsRow(const itemDef_s *item);
bool ZMSaverUi_IsSyntheticCategory(const itemDef_s *item);
void ZMSaverUi_PrepareSettingsMenu(UiContext *dc, menuDef_t *menu);
void ZMSaverUi_PreparePauseMenu(UiContext *dc, menuDef_t *menu);
bool ZMSaverUi_HandleKey(int localClientNum, UiContext *dc, menuDef_t *menu, int key, int down);
bool ZMSaverUi_RunEventScript(int localClientNum, UiContext *dc, itemDef_s *item, const char *eventName);
void ZMSaverUi_BeforeMenuPaint(menuDef_t *menu);
void ZMSaverUi_AfterMenuPaint(UiContext *dc, menuDef_t *menu);
bool ZMSaverUi_PaintItemBg(UiContext *dc, itemDef_s *item);
void ZMSaverUi_StyleItemText(UiContext *dc, itemDef_s *item, bool *fitText, float *extraPad,
                             float color[4], int *textStyle, bool *drawArrows, bool *mapSwitcherArrows);
void ZMSaverUi_Tick(int localClientNum, UiContext *dc);
#endif
