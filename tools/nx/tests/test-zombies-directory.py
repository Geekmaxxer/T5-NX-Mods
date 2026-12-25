"""Exercise the actual Zombies directory menus and co-op launch without starting the game."""
from pathlib import Path
import argparse
import os
import re
import struct
import subprocess

p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--compiler', default='C:/msys64/ucrt64/bin/g++.exe')
p.add_argument('--zone-dir', type=Path, default=Path('F:/pluto_t5_full_game/kbz'))
a = p.parse_args()
root = Path(__file__).resolve().parents[3]
out = root / 'build-nx/zombies-directory-tests'
out.mkdir(parents=True, exist_ok=True)
env = dict(os.environ)
env['PATH'] = str(Path(a.compiler).parent) + os.pathsep + env.get('PATH', '')

# Check the real shipped entry points and templates, rather than assuming MP
# menu names/actions also exist in the SP frontend zone.
parser = (root / 'tools/nx/tests/test-splitscreen-frontend.py').read_text()
parser = parser[parser.index('def menu_items('):parser.index('\nsp=menu_items')]
parser = parser.replace('result.append(dict(', '''td=ptr(item,224);exp=ptr(td,64);rp=ptr(exp,16);keys=[]
   if exp and rp and num(item,176) in (1,3):
    keys=[string(ptr(rp,k*24+16)) for k in range(num(exp,12)) if num(rp,k*24)==0 and num(rp,k*24+8)==2]
   result.append(dict(expression_keys=keys,''')
scope = dict(Path=Path, struct=struct)
exec(parser, scope)
rows = scope['menu_items']('frontend', 'menu_xboxlive', a.zone_dir)
if rows is not None:
    assert sum('@MPUI_FIND_MATCH_CAPS' in x['expression_keys'] for x in rows) == 4
    assert sum('@MPUI_CUSTOM_MATCH_CAPS' in x['expression_keys'] for x in rows) == 4
    templates = scope['menu_items']('frontend', 'mods_menu', a.zone_dir)
    assert any(x['type'] == 4 and x['name'] == 'modlist' for x in templates)
    assert any(x['type'] == 3 for x in templates)
    picker = scope['menu_items']('frontend', 'levels_zombie', a.zone_dir)
    assert any('startlevel 0' in action for x in picker for action in x['actions'])
    print('PASS: shipped Zombies Find/Private layers, SP browser templates and native map-picker callback', flush=True)
else:
    print('SKIP: frontend.kbz unavailable for shipped Zombies menu checks', flush=True)

code = r'''
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#include <openblops_directory/directory_engine.h>
#include <openblops_directory/directory_protocol.h>
#include <algorithm>
#include <cassert>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#ifdef _WIN32
#define strcasecmp _stricmp
#define strncasecmp _strnicmp
#else
#include <strings.h>
#endif
#include <list>
#include <map>
#include <string>
#include <vector>
struct rectDef_s {float x=0,y=0,w=0,h=0;int horzAlign=0,vertAlign=0;};
struct Material {const char *name;};
const char *Material_GetName(Material *material){return material->name;}
struct windowDef_t {const char *name=nullptr,*group=nullptr;rectDef_s rect,rectClient;int staticFlags=0,dynamicFlags[1]{},ownerDraw=0,style=0,border=0;Material *background=nullptr;float foreColor[4]{},backColor[4]{},borderColor[4]{},borderSize=0;};
struct Rpn {int type=0;struct {struct {int dataType=2;struct {const char *string=nullptr;} internals;} constant;} data;};
struct ExpressionStatement {Rpn *rpn=nullptr;int numRpn=0;};
constexpr int VAL_STRING=2;
struct textExp_s {ExpressionStatement textExp;};
struct GenericEventScript {const char *action=nullptr;GenericEventScript *next=nullptr;};
struct GenericEventHandler {const char *name=nullptr;GenericEventScript *eventScript=nullptr;GenericEventHandler *next=nullptr;};
struct columnInfo_s {int elementStyle=0,maxChars=0;rectDef_s rect;};
struct listBoxDef_s {float special=0,elementWidth=0,elementHeight=0;int numColumns=0,cursorPos[1]{},startPos[1]{},endPos[1]{},rowCount=0,maxRows=0,notselectable=0,noScrollBars=0;void *rows=nullptr;columnInfo_s columnInfo[16];};
struct editFieldDef_s {int maxChars=0,maxPaintChars=0;};
struct multiDef_s {int count=0;const char *dvarList[32]{};float dvarValue[32]{};};
struct focusItemDef_s {union {listBoxDef_s *listBox;editFieldDef_s *editField;multiDef_s *multi;}focusTypeData{};};
struct textDef_s {const char *text=nullptr;textExp_s *textExpData=nullptr;rectDef_s textRect[1];struct {focusItemDef_s *focusItemDef=nullptr;} textTypeData;int alignment=0,textAlignMode=0,textStyle=0;float textalignx=0,textaligny=0,textscale=0;};
struct itemDef_s {windowDef_t window;int type=0,dataType=0,ui3dWindowId=0;const char *dvar=nullptr,*dvarTest=nullptr,*enableDvar=nullptr;int dvarFlags=0;ExpressionStatement visibleExp,forecolorAExp;unsigned long long showBits=0,hideBits=0;void *rectExpData=nullptr,*animInfo=nullptr;menuDef_t *parent=nullptr;GenericEventHandler *onEvent=nullptr;struct {textDef_s *textDef=nullptr;}typeData;};
struct menuDef_t {windowDef_t window;rectDef_s initialRectInfo;int ui3dWindowId=0,fullScreen=0,cursorItem[1]{},openFadingTime=0,closeFadingTime=0,openSlideDirection=0,closeSlideDirection=0,fadeTimeCounter=0,slideTimeCounter=0,itemCount=0;void *onKey=nullptr;GenericEventHandler *onEvent=nullptr;ExpressionStatement visibleExp,rectXExp,rectYExp;unsigned long long showBits=0,hideBits=0;itemDef_s **items=nullptr;};
struct UiContext {menuDef_t *Menus[600]{};int menuCount=0,openMenuCount=0,contextIndex=0;};
struct UI {UiContext uiDC;}ui;
struct {int numunrankedservers=0;struct {int clients=0;}unrankedServers[256];}cls;
struct {struct {bool enabled=true;}current;}running;
auto *com_sv_running=&running;
std::map<std::string,std::string> vars{{"mapname","frontend"},{"bo1_directory_name","Co-op host"}};
std::vector<std::string> commands,scripts,opened;
menuDef_t *focused=nullptr;
int splitResets=0,refreshes=0,joins=0,cancelJoins=0,cancelRefreshes=0,accepts=0,cancels=0;
bool pendingPassword=false;
int I_stricmp(const char *a,const char *b){return strcasecmp(a,b);}
int I_strnicmp(const char *a,const char *b,int n){return strncasecmp(a,b,n);}
struct StringTable {int columnCount=13;} maps;
union XAssetHeader {StringTable *stringTable;};
struct {int mapCount=1;struct {const char *mapLoadName,*mapName;}mapList[1]{{"vorkuta","Vorkuta"}};}sharedUiInfo;
void StringTable_GetAsset(const char *name,XAssetHeader *asset){assert(!strcmp(name,"maps/mapsTable.csv"));asset->stringTable=&maps;}
const char *StringTable_Lookup(const StringTable *table,int keyColumn,const char *map,int nameColumn){
 assert(table==&maps&&keyColumn==0&&nameColumn==3);
 if (!strcmp(map,"zombie_theater")) return "MENU_ZOMBIE_THEATER_CAPS";
 if (!strcmp(map,"zombie_pentagon")) return "MENU_ZOMBIE_PENTAGON_CAPS";
 return "";
}
char *UI_SafeTranslateString(const char *key){
 if (!strcmp(key,"MENU_MAP")) return const_cast<char *>("MAP");
 if (!strcmp(key,"OPENBLOPS_BROWSER_COUNTS")) return const_cast<char *>("Players: %d, servers: %d");
 if (!strcmp(key,"MENU_ZOMBIE_THEATER_CAPS")) return const_cast<char *>("KINO DER TOTEN");
 if (!strcmp(key,"MENU_ZOMBIE_PENTAGON_CAPS")) return const_cast<char *>("\"FIVE\"");
 return const_cast<char *>(key);
}
#ifndef __cdecl
#define __cdecl
#endif
bool Item_IsTextDefType(const itemDef_s *i){return i->type!=0;}
void I_strncpyz(char *d,const char *s,size_t n){snprintf(d,n,"%s",s);}
void Dvar_SetStringByName(const char *n,const char *v){vars[n]=v;}
const char *Dvar_GetString(const char *n){return vars[n].c_str();}
void Dvar_SetBoolByName(const char *n,bool v){vars[n]=v?"1":"0";}
void Dvar_SetIntByName(const char *n,int v){vars[n]=std::to_string(v);}
int Dvar_GetInt(const char *n){return atoi(vars[n].c_str());}
void _Dvar_RegisterString(const char *n,const char *v,int,const char*){vars.emplace(n,v);}
void _Dvar_RegisterInt(const char *n,int v,int,int,int,const char*){vars.emplace(n,std::to_string(v));}
UI *UI_GetInfo(int){return &ui;}
bool Com_IsMenuLevel(const char*){return vars["mapname"]=="frontend";}
bool Com_IsZombieMap(const char *map){return !strncmp(map,"zombie_",7);}
bool Dvar_GetBool(const char *name){return vars[name]=="1";}
enum {CA_DISCONNECTED=0,CA_CONNECTING=3,CA_CONNECTED=6};
int clientState=CA_DISCONNECTED;
int CL_GetLocalClientConnectionState(int){return clientState;}
bool guestConnected=false,splitSelected=false;
bool CL_IsSplitGuest(int){return guestConnected;}
bool CL_SplitScreenSessionRequested(){return splitSelected;}
void CL_SplitScreenResetSession(){++splitResets;}
bool UI_SplitScreenStartZombieMap(int, const char *){return false;}
void Com_Printf(int,const char*,...){}
char *va(const char *f,...){static char b[1024];va_list a;va_start(a,f);vsnprintf(b,sizeof(b),f,a);va_end(a);return b;}
void Cbuf_AddText(int,const char *s){commands.emplace_back(s);}
// Folders end in '/'. Lists are handed out like Sys_ListFiles' and must be freed.
std::map<std::string,std::vector<std::string>> fsDirs;std::list<std::string> fsNames;int openLists=0,syncs=0;
struct HunkUser;
HunkUser **Sys_ListFiles(char *dir,char *ext,char *filter,int *n,int subs){
 assert(!filter);*n=0;auto *list=new const char*[64]{};const size_t e=ext?strlen(ext):0;
 for(auto &entry:fsDirs[dir]){
  const bool folder=entry.back()=='/';if(folder!=bool(subs))continue;
  const std::string name=folder?entry.substr(0,entry.size()-1):entry;
  if(e&&(name.size()<=e+1||name[name.size()-e-1]!='.'||strcasecmp(name.c_str()+name.size()-e,ext)))continue;
  fsNames.push_back(name);list[(*n)++]=fsNames.back().c_str();
 }
 if(!*n){delete[] list;return nullptr;}
 ++openLists;return (HunkUser **)list;
}
void FS_FreeFileList(const char **list){if(!list)return;--openLists;delete[] list;}
int FS_ReadFile(const char*,void **buf){if(buf)*buf=nullptr;return -1;}
void FS_FreeFile(void*){}
Material *Material_RegisterHandle(const char *n,int){static Material m{"fallback"};m.name=n;return &m;}
Material *Material_RegisterModIwi(const char *n,const char*){static Material m{"modiwi"};m.name=n;return &m;}
int Item_SetFocus(int,UiContext*,itemDef_s*,float,float){return 1;}
struct {struct {bool enabled=true;}current;}fastFile;auto *useFastFile=&fastFile;
void DB_SyncXAssets(){++syncs;}
const char *Directory_Status(){return "Ready to join";}
void Directory_CancelJoin(){++cancelJoins;}
void Directory_CancelRefresh(){++cancelRefreshes;}
bool Directory_AcceptJoinPassword(){if(!pendingPassword)return false;pendingPassword=false;++accepts;return true;}
void Directory_CancelJoinPassword(){if(pendingPassword)++cancels;pendingPassword=false;vars["password"]="";vars["ui_directory_joinPassword"]="";}
void UI_StartServerRefresh(int,int,int){++refreshes;}
void UI_RunMenuScript_JoinServer(int,int){++joins;}
bool Directory_Source(int source){return source==0;}
bool Directory_HasPasswordPrompt(){return pendingPassword;}
bool Window_HasFocus(int,const windowDef_t *window){return (window->dynamicFlags[0]&2)!=0;}
itemDef_s *Menu_FindItemByName(menuDef_t *menu,const char *name){
 for(int i=0;i<menu->itemCount;++i)
  if(menu->items[i]->window.name&&!strcmp(menu->items[i]->window.name,name))return menu->items[i];
 return nullptr;
}
listBoxDef_s *Item_GetListBoxDef(itemDef_s *item){return item->typeData.textDef->textTypeData.focusItemDef->focusTypeData.listBox;}
int rows=2,selectedRow=-1,focusMoves=0;
int Menu_GetCursorItem(int,menuDef_t *menu){return menu->cursorItem[0];}
int UI_FeederCount(int,int,float,listBoxDef_s*){return rows;}
void UI_FeederSelection(int,int,float,int row){selectedRow=row;}
itemDef_s *Menu_SetPrevCursorItem(int,UiContext*,menuDef_t*,int){--focusMoves;return nullptr;}
itemDef_s *Menu_SetNextCursorItem(int,UiContext*,menuDef_t*,int,int){++focusMoves;return nullptr;}
'''
code += (root / 'src/ui/keycodes.h').read_text().replace('#pragma once', '').replace(': __int32', ': int')
code += r'''
int Item_ListBox_HandleKey(int,UiContext*,itemDef_s *item,int key,int down,int force){
 assert(force&&down);
 auto &row=Item_GetListBoxDef(item)->cursorPos[0];
 if(rows)row=std::clamp(row+(key==K_UPARROW?-1:1),0,rows-1);
 return 1;
}
#ifdef KISAK_NX
struct UiNxTextRequest {const char *header=nullptr;bool headerIsUtf8=false;const char *initialText="";int maxChars=255;bool password=false;int filter=0;};
int keyboardResult=0,keyboardsClosed=0;
const char *keyboardText="pad password";
const char *SEH_GetPortString(const char *key,bool utf8){assert(utf8);return key;}
bool Directory_UpdateControllerKey(int,UiContext*,menuDef_t*,int){return false;}
bool UI_NX_EditText(const UiNxTextRequest &request,char *text,size_t size){
 assert(request.headerIsUtf8);
 assert(!strcmp(request.header,"OPENBLOPS_SERVER_PASSWORD")||!strcmp(request.header,"OPENBLOPS_SERVER_NAME"));
 assert(request.password&&request.maxChars==32);
 ++keyboardsClosed;
 if(keyboardResult)return false;
 snprintf(text,size,"%s",keyboardText);
 return true;
}
void Com_PrintWarning(int,const char*,...){}
bool Item_IsTextField(const itemDef_s *item){return item->type==5;}
#endif
menuDef_t *Menus_FindByName(UiContext *dc,const char *n){for(int i=0;i<dc->menuCount;++i)if(!strcmp(dc->Menus[i]->window.name,n))return dc->Menus[i];return nullptr;}
// The frontend menus a player passes through before Zombies' online menu.
std::vector<std::string> openStack{"main","main_online","menu_xboxlive"};
void syncOpenMenus(UiContext *dc){dc->openMenuCount=int(openStack.size());}
bool frontendMenu(const char *n){for(const char *f:{"main","main_text","main_lockout","main_online","menu_xboxlive"})if(!strcmp(n,f))return true;return false;}
int Menus_OpenByName(int,UiContext *dc,const char *n){auto *m=Menus_FindByName(dc,n);assert(m||frontendMenu(n));if(m)Directory_MenuOpening(0,dc,m);focused=m;opened.emplace_back(n);openStack.emplace_back(n);syncOpenMenus(dc);return 1;}
void Menus_CloseByName(int,UiContext *dc,const char *n){
 if(focused&&!strcmp(focused->window.name,n))focused=nullptr;
 openStack.erase(std::remove(openStack.begin(),openStack.end(),std::string(n)),openStack.end());syncOpenMenus(dc);
}
void Menus_CloseAll(int,UiContext *dc){
 focused=nullptr;openStack.clear();syncOpenMenus(dc);
 // The shipped frontend can regain focus during close callbacks.
 vars["onlinegame"]="1";
 vars["g_password"]="callback-reset";
 vars["bo1_directory_name"]="callback-reset";
}
void Item_RunScript(int,UiContext*,itemDef_s*,const char *s){scripts.emplace_back(s);}
std::string queuedLaunch;
void Com_QueueModLaunch(const char *cmd){queuedLaunch = cmd ? cmd : "";}
'''
ui_source = (root / 'src/ui/ui_main.cpp').read_text()
code += ui_source[ui_source.index('char *__cdecl UI_GetMapDisplayName('):
                  ui_source.index('char *__cdecl UI_GetMapDisplayNameFromPartialLoadNameMatch(')]
engine = (root / 'src/openblops_directory/directory_engine.cpp').read_text()
sanitize_start = engine.index('void Directory_SanitizeModTag(')
sanitize_end = engine.index('{', sanitize_start) + 1
sdepth = 1
while sdepth:
    sdepth += (engine[sanitize_end] == '{') - (engine[sanitize_end] == '}')
    sanitize_end += 1
code += engine[sanitize_start:sanitize_end] + '\n'
source = (root / 'src/openblops_directory/directory_zombies.cpp').read_text()
code += re.sub(r'^#include[^\n]*\n', '', source, flags=re.M)
controller = engine.index('#ifdef KISAK_NX\nstatic bool EditDirectoryText(')
code += engine[controller:engine.index('bool Directory_UpdateBrowserCounts()', controller)]
for signature in ['static bool Directory_IsSplitScreenHost(', 'static bool Directory_IsCompatibleHostMap(']:
    start = engine.index(signature)
    end = engine.index('{', start) + 1
    depth = 1
    while depth:
        depth += (engine[end] == '{') - (engine[end] == '}')
        end += 1
    code += engine[start:end] + '\n'
condition = re.search(r'bool hosting = (.*?);', engine, re.S).group(1)
code += '''
enum {SS_GAME=2};struct {int state=SS_GAME;}sv;struct {bool clients=true;}svs;
struct {struct {bool enabled=true;}current;}publication;
auto *publish=&publication;
bool Hosting(){bool localSplitScreen=Directory_IsSplitScreenHost();return ''' + condition + ';}\n'
code += r'''
itemDef_s *find(menuDef_t *m,const char *n){for(int i=0;i<m->itemCount;++i)if(m->items[i]->window.name&&!strcmp(m->items[i]->window.name,n))return m->items[i];assert(false);return nullptr;}
void press(itemDef_s *i,const char *e="action"){assert(Directory_HandleMenuEvent(0,&ui.uiDC,i,e));}
void lifecycle(menuDef_t *m,const char *e){itemDef_s i;i.parent=m;Directory_HandleMenuEvent(0,&ui.uiDC,&i,e);}
int main(){
 auto *dc=&ui.uiDC;syncOpenMenus(dc);
 menuDef_t base;base.window.name="mods_menu";
 Material coop{"menu_background_coop_blurred"};
 itemDef_s frame,text,list;
 frame.window.rect=frame.window.rectClient={-100,65,840,355,4,4};
 frame.window.background=&coop;
 textDef_s tx,lt;focusItemDef_s tf,lf;listBoxDef_s lb;
 text.window.name="template_button";text.type=text.dataType=3;text.typeData.textDef=&tx;tx.text="ORIGINAL";tx.textTypeData.focusItemDef=&tf;
 list.window.name="modlist";list.type=list.dataType=4;list.typeData.textDef=&lt;lt.textTypeData.focusItemDef=&lf;lf.focusTypeData.listBox=&lb;
 lb.special=9;lb.cursorPos[0]=7;lb.elementHeight=19;
 itemDef_s *items[]={&frame,&text,&list};base.items=items;base.itemCount=3;dc->Menus[dc->menuCount++]=&base;
 assert(Directory_ZombiesPrepareMenus(dc));assert(dc->menuCount==4);
 assert(Directory_ZombiesPrepareMenus(dc));assert(dc->menuCount==4); // no duplicated definitions
 auto *browser=Menus_FindByName(dc,browserName),*host=Menus_FindByName(dc,hostName),*popup=Menus_FindByName(dc,passwordName);
 assert(browser&&host&&popup&&browser->ui3dWindowId==-1&&host->fullScreen);
 for (auto *panel : {browser,host}) {
  auto *background=panel->items[0];
  const auto &rect=background->window.rectClient;
  assert(background->window.background==&coop&&background->window.backColor[3]==1);
  assert(rect.x==0&&rect.y==0&&rect.w==640&&rect.h==480&&rect.horzAlign==4&&rect.vertAlign==4);
 }
 assert(frame.window.rect.y==65&&frame.window.rect.h==355);
 assert(!strcmp(UI_GetMapDisplayName("vorkuta"),"Vorkuta"));
 assert(!strcmp(UI_GetMapDisplayName("zombie_custom"),"zombie_custom"));
 auto *browserItem=find(browser,"browser");auto *liveList=browserItem->typeData.textDef->textTypeData.focusItemDef->focusTypeData.listBox;
 assert(browserItem->typeData.textDef->textaligny==-4.0f&&browserItem->typeData.textDef->textalignx==4.0f);
 assert(liveList!=&lb&&liveList->special==2&&liveList->cursorPos[0]==0&&lb.cursorPos[0]==7&&lb.special==9);
 assert(tx.text==std::string("ORIGINAL")&&text.window.name==std::string("template_button")&&base.itemCount==3&&base.items==items);
 assert(strstr(browser->onEvent->eventScript->action,"PopulateServers"));
 assert(strstr(find(browser,"header_server")->onEvent->eventScript->action,"ServerSort 3"));
 assert(strstr(browserItem->onEvent->next->next->next->eventScript->action,"JoinServer"));
 // A pad can move and join even when the mouse is outside the list.
 browserItem->window.dynamicFlags[0]|=2;
 assert(Directory_HandleControllerKey(0,dc,browser,K_DPAD_DOWN)&&liveList->cursorPos[0]==1);
 assert(Directory_HandleControllerKey(0,dc,browser,K_BUTTON_A)&&selectedRow==1&&joins==1);
 assert(Directory_HandleControllerKey(0,dc,browser,K_UPARROW)&&liveList->cursorPos[0]==0);
 assert(Directory_HandleControllerKey(0,dc,browser,K_APAD_RIGHT)&&focusMoves==1);
 assert(Directory_HandleControllerKey(0,dc,browser,K_BUTTON_X)&&refreshes==1);
 assert(!Directory_HandleControllerKey(0,dc,browser,K_BUTTON_B));
 rows=0;
 assert(Directory_HandleControllerKey(0,dc,browser,K_BUTTON_A)&&joins==1);
 rows=2;
#ifdef KISAK_NX
 pendingPassword=true;
 auto *passwordField=find(popup,"directory_join_password");
 for(int i=0;i<popup->itemCount;++i)if(popup->items[i]==passwordField)popup->cursorItem[0]=i;
 passwordField->window.dynamicFlags[0]|=2;
 assert(Directory_HandleControllerKey(0,dc,popup,K_BUTTON_A)&&keyboardsClosed==1);
 assert(vars["ui_directory_joinPassword"]=="pad password"&&vars["password"].empty()&&!pendingPassword&&accepts==1);
 pendingPassword=true;
 keyboardResult=1;keyboardText="cancelled input";
 assert(Directory_HandleControllerKey(0,dc,popup,K_BUTTON_A)&&keyboardsClosed==2);
 assert(vars["ui_directory_joinPassword"]=="pad password"&&pendingPassword);
 pendingPassword=false;
 accepts=0;
#endif
 joins=refreshes=0;
 press(find(browser,"directory_refresh"));press(find(browser,"directory_join"));assert(refreshes==1&&joins==1);
 Menus_OpenByName(0,dc,browserName);press(find(browser,"directory_back"));assert(cancelJoins==1&&cancelRefreshes==1&&!focused);
 // Real SP online menu has normal/disabled buttons and separate text highlights.
 menuDef_t online;online.window.name="menu_xboxlive";
 itemDef_s entries[8];textDef_s texts[8];itemDef_s *ep[8];
 for(int i=0;i<8;++i){entries[i]=text;entries[i].parent=&online;entries[i].typeData.textDef=&texts[i];entries[i].window.name="stock";entries[i].type=entries[i].dataType=i%2?1:3;texts[i]=tx;texts[i].text=i<4?"@MPUI_FIND_MATCH_CAPS":"@MPUI_CUSTOM_MATCH_CAPS";ep[i]=&entries[i];}
 GenericEventScript stockFocusScript;stockFocusScript.action="setLocalVarInt ui_highlight 1 ; setLocalVarString ui_choicegroup xboxlive ;";
 GenericEventHandler stockFocusEvent;stockFocusEvent.name="onFocus";stockFocusEvent.eventScript=&stockFocusScript;
 for(int i=0;i<8;++i){entries[i].onEvent=&stockFocusEvent;entries[i].visibleExp.numRpn=i+1;entries[i].window.foreColor[0]=i%2?0:1;entries[i].window.foreColor[3]=(i%4<2)?1:.45f;}
 online.items=ep;online.itemCount=8;Directory_MenuOpening(0,dc,&online);
 assert(online.itemCount==8&&online.items!=ep);assert(entries[0].window.name==std::string("stock"));
 for(int i=0;i<8;++i){assert(online.items[i]->onEvent==&stockFocusEvent&&online.items[i]->visibleExp.numRpn==i+1);assert(online.items[i]->window.foreColor[0]==(i%2?0:1)&&online.items[i]->window.foreColor[3]==1);}
 assert(find(&online,"directory_zombie_browser")->typeData.textDef->text==std::string("@OPENBLOPS_SERVER_BROWSER"));
 assert(find(&online,"directory_zombie_host")->typeData.textDef->text==std::string("@OPENBLOPS_HOST_MATCH"));
 Directory_MenuOpening(0,dc,&online);assert(online.itemCount==8);
 vars["bo1_directory_publish"]="1";press(find(&online,"directory_zombie_browser"));assert(focused==browser&&vars["bo1_directory_publish"]=="0");
 vars["ui_mapname"]="zombie_theater";press(find(&online,"directory_zombie_host"));assert(focused==host&&configuringHost);
 assert(!strcmp(find(host,"directory_map")->typeData.textDef->text,"MAP: KINO DER TOTEN"));
 press(find(host,"directory_change_map"));assert(choosingMap&&scripts.back().find("levels_zombie")!=std::string::npos);
 assert(!Directory_StartZombieMapNotify(1,"startlevel 0")&&!Directory_StartZombieMapNotify(0,"other"));
 vars["ui_load_level"]="zombie_pentagon";assert(Directory_StartZombieMapNotify(0,"startlevel 0"));
 assert(focused==host&&selectedMap=="zombie_pentagon"&&commands.empty()&&vars["bo1_directory_publish"]=="0");
 assert(!strcmp(find(host,"directory_map")->typeData.textDef->text,"MAP: \"FIVE\""));
 press(find(host,"directory_change_map"));vars["ui_load_level"]="zombietron";
 assert(Directory_StartZombieMapNotify(0,"startlevel 0")&&selectedMap=="zombie_pentagon"&&hostNotice[0]&&commands.empty());
 press(find(host,"directory_change_map"));vars["ui_load_level"]="zombie_theater;quit";
 assert(Directory_StartZombieMapNotify(0,"startlevel 0")&&selectedMap=="zombie_pentagon"&&commands.empty());
 menuDef_t picker;picker.window.name="levels_zombie";press(find(host,"directory_change_map"));lifecycle(&picker,"onESC");assert(!choosingMap&&focused==host);
 vars["bo1_directory_name"]="My Zombies";vars["g_password"]="secret";vars["bo1_zombie_maxplayers"]="3";vars["playlist_enabled"]="1";
 press(find(host,"directory_start"));
 assert(commands.size()==1&&commands[0].find("map zombie_pentagon\n")!=std::string::npos);
 assert(vars["onlinegame"]=="0"&&vars["systemlink"]=="1"&&vars["sv_maxclients"]=="3"&&vars["party_maxplayers"]=="3");
 assert(vars["playlist_enabled"]=="0"&&vars["bo1_directory_publish"]=="1"&&vars["splitscreen"]=="0");
 assert(vars["g_password"]=="secret"&&vars["bo1_directory_name"]=="My Zombies"&&vars["sv_hostname"]=="My Zombies"&&vars["g_gametype"]=="zom");
 assert(!Directory_StartHostMatch());
 vars["mapname"]="zombie_pentagon";Directory_FrontendFrame();assert(!startingHost&&vars["bo1_directory_publish"]=="1");
 vars["mapname"]="frontend";Directory_FrontendFrame();assert(vars["bo1_directory_publish"]=="0"&&runningHostMap.empty());
 for(int n:{1,2,4,18}){vars["bo1_zombie_maxplayers"]=std::to_string(n);Directory_ApplyHostPlayerLimit("zom",true);assert(vars["sv_maxclients"]==std::to_string(std::min(n,4)));}
 pendingPassword=true;vars["ui_directory_joinPassword"]="typed";vars["password"]="";
 auto *field=find(popup,"directory_join_password");assert(!strcmp(field->dvar,"ui_directory_joinPassword"));
 press(field,"onAccept");assert(accepts==1&&joins==1);
 pendingPassword=true;press(find(popup,"directory_password_cancel"));assert(!pendingPassword&&cancels==1&&vars["ui_directory_joinPassword"].empty());
 pendingPassword=true;lifecycle(popup,"onClose");assert(!pendingPassword&&cancels==2);
 pendingPassword=true;lifecycle(popup,"onESC");assert(!pendingPassword&&cancels==3);
 cls.numunrankedservers=2;cls.unrankedServers[0].clients=2;cls.unrankedServers[1].clients=3;
 Directory_FrontendFrame();assert(strstr(browserCounts,"Players: 5, servers: 2")&&strstr(browserStatus,"Ready to join"));
 vars["mapname"]="zombie_theater";assert(Hosting());
 for(const char *map:{"frontend","vorkuta","zombietron","mp_nuked"}){vars["mapname"]=map;assert(!Hosting());}
 vars["mapname"]="zombie_theater";vars["zombietron"]="1";assert(!Hosting());vars["zombietron"]="0";
 vars["splitscreen"]="1";assert(!Hosting());vars["splitscreen"]="0";
#ifdef KISAK_EXPERIMENTAL_SPLITSCREEN
 splitSelected=true;assert(!Hosting());splitSelected=false;guestConnected=true;assert(!Hosting());guestConnected=false;
#endif
 assert(Hosting());publication.current.enabled=false;assert(!Hosting());publication.current.enabled=true;
 menuDef_t rootMenu;rootMenu.window.name="main_online";
 itemDef_s onlineEntry=text,soloEntry=text,soloBar,splitEntry;onlineEntry.window.name="online_button1";soloEntry.window.name="online_button2";
 soloEntry.window.rect=soloEntry.window.rectClient={40,200,300,20,0,0};
 soloBar.window.name="stock_bar";soloBar.window.style=1;soloBar.window.dynamicFlags[0]=0x10004;soloBar.window.rect=soloBar.window.rectClient={30,200,320,20,0,0};
 // SPLIT SCREEN (ui_splitscreen.cpp) is already a copy of Solo one row down.
 splitEntry=soloEntry;splitEntry.window.name="kisak_split_screen";splitEntry.window.rect.y=splitEntry.window.rectClient.y=220;
 onlineEntry.parent=soloEntry.parent=soloBar.parent=splitEntry.parent=&rootMenu;itemDef_s *rootItems[]={&onlineEntry,&soloBar,&soloEntry,&splitEntry};rootMenu.items=rootItems;rootMenu.itemCount=4;
 Directory_MenuOpening(0,dc,&rootMenu);assert(rootMenu.itemCount==6);
 Directory_MenuOpening(0,dc,&rootMenu);assert(rootMenu.itemCount==6);
 {
  // MODS sits under SPLIT SCREEN with its own copy of Solo's highlight bar.
  auto *row=find(&rootMenu,"openblops_custom_maps"),*bar=find(&rootMenu,"openblops_custom_maps_hl");
  assert(row->typeData.textDef->text==std::string("@MENU_MODS_CAPS")&&row->window.rect.y==240&&row->window.rect.x==40);
  assert(bar->window.rect.y==240&&bar->window.style==1&&bar->window.dynamicFlags[0]==0x10000&&soloBar.window.rect.y==200);
  assert(strstr(row->onEvent->next->eventScript->action,"show openblops_custom_maps_hl"));
  // Mods are listed once per folder (not split per map), with UNMODDED BLACK OPS at row 0.
  vars["fs_homepath"]="H";vars["fs_basepath"]="B";vars["fs_game"]="mods/zm_mod";
  auto dir=[](std::string path){for(auto &c:path)if(c=='/')c=char(92);return path;}; // engine paths use backslashes
  fsDirs[dir("H/mods")]={"zm_mod/","nomod/","overhaul/","notes.txt"};
  fsDirs[dir("H/mods/zm_mod")]={"mod.ff","zombie_custom.ff","zombie_custom2.ff","zombie_custom_load.ff","mp_x.ff","en_zombie_custom.ff","zombie_theater_patch_override.ff","readme.txt"};
  fsDirs[dir("H/mods/nomod")]={"zombie_lost.ff"};
  fsDirs[dir("H/mods/overhaul")]={"mod.kbz","zombie_theater_patch_override.kbz"};
  fsDirs[dir("B/mods")]={"zm_mod/","third/"};fsDirs[dir("B/mods/third")]={"MOD.FF","zombie_third.ff"};
  fsDirs[dir("B/mods/zm_mod")]={"mod.ff","zombie_shadowed.ff"};
  const int menus=dc->menuCount;
  press(row);auto *custom=Menus_FindByName(dc,"openblops_custom_maps_menu");
  assert(custom&&focused==custom&&dc->menuCount==menus+1&&!openLists&&!custom->fullScreen);
  assert(find(custom,"custom_map_0")->typeData.textDef->text==std::string("MENU_UNLOAD_MODS_CAPS"));
  assert(find(custom,"custom_map_1")->typeData.textDef->text==std::string("overhaul"));
  assert(find(custom,"custom_map_2")->typeData.textDef->text==std::string("third"));
  assert(find(custom,"custom_map_3")->typeData.textDef->text==std::string("zm_mod"));
  for(int i=0;i<custom->itemCount;++i)assert(!custom->items[i]->window.name||strcmp(custom->items[i]->window.name,"custom_map_4"));
  assert(strstr(custom->onEvent->eventScript->action,"setFocus custom_map_3")); // active mod focused initially
  // Selecting any mod loads it (sets fs_game + vid_restart) and stays in menus (no queued map launch).
  press(find(custom,"custom_map_2"));
  assert(vars["fs_game"]=="mods/third"&&commands.back()==std::string("vid_restart")+char(10)&&queuedLaunch.empty()&&syncs==1);
  // Selecting UNMODDED BLACK OPS unloads fs_game back to vanilla without launching a map.
  press(row);custom=Menus_FindByName(dc,"openblops_custom_maps_menu");assert(dc->menuCount==menus+1);
  press(find(custom,"custom_map_0"));
  assert(vars["fs_game"].empty()&&commands.back()==std::string("vid_restart")+char(10)&&queuedLaunch.empty()&&syncs==2);
  // Controller D-pad navigation & >14 scrollable list check.
  fsDirs.clear();
  std::vector<std::string> manyMods={"alpha/","beta/"};
  for(int m=0;m<16;++m)manyMods.push_back("mod_"+std::to_string(m)+"/");
  fsDirs[dir("H/mods")]=manyMods;
  fsDirs[dir("H/mods/alpha")]={"mod.kbz"};fsDirs[dir("H/mods/beta")]={"mod.kbz"};
  for(int m=0;m<16;++m)fsDirs[dir("H/mods/mod_"+std::to_string(m))]={"mod.kbz"};
  press(row);custom=Menus_FindByName(dc,"openblops_custom_maps_menu");
  assert(find(custom,"mods_scroll_indicator")->typeData.textDef->text[0]!=0);
  for(int s=0;s<16;++s)assert(Directory_HandleControllerKey(0,dc,custom,K_DPAD_DOWN));
  assert(Directory_HandleControllerKey(0,dc,custom,K_BUTTON_B)&&!focused);
  // CUSTOM MAPS tab appears on levels_zombie and settings ONLY when loaded mod has non-stock maps.
  menuDef_t soloPicker=picker;soloPicker.window.name="levels_zombie";
  menuDef_t privSettings;privSettings.window.name="settings";
  itemDef_s stockItem=text,stockTitle=text;stockTitle.type=stockTitle.dataType=1;stockTitle.window.rect=stockTitle.window.rectClient={-269,-186,200,20,2,2};
  stockItem.parent=&soloPicker;stockItem.window.name="stock_map_0";stockItem.window.rect=stockItem.window.rectClient={-270,-125,200,17,2,2};
  stockTitle.parent=&soloPicker;itemDef_s *spItems[]={&stockTitle,&stockItem};soloPicker.items=spItems;soloPicker.itemCount=2;
  itemDef_s privItem=stockItem,privTitle=stockTitle;privItem.parent=&privSettings;privTitle.parent=&privSettings;
  itemDef_s *psItems[]={&privTitle,&privItem};privSettings.items=psItems;privSettings.itemCount=2;
  fsDirs.clear();
  fsDirs[dir("H/mods/mindshare")]={"mod.kbz","zombie_moon.kbz","zombie_marduk.kbz"};
  fsDirs[dir("H/mods/reawakened")]={"mod.kbz","zombie_theater_patch_override.kbz"};
  vars["fs_game"]="mods/reawakened";
  Directory_MenuOpening(0,dc,&soloPicker);
  assert(!Directory_IsHiddenMapTabItem(0,&stockItem)); // no custom maps -> stock menu untouched
  vars["fs_game"]="mods/mindshare";
  Directory_MenuOpening(0,dc,&soloPicker);Directory_MenuOpening(0,dc,&privSettings);
  assert(find(&soloPicker,"ob_map_tab_custom")&&find(&privSettings,"ob_map_tab_custom"));
  assert(find(&soloPicker,"ob_cmap_row_0")->typeData.textDef->text==std::string("MARDUK"));
  assert(activeModCustomMaps.size()==1&&Directory_IsHiddenMapTabItem(0,find(&soloPicker,"ob_cmap_row_1"))); // zombie_moon excluded as stock
  assert(!Directory_IsHiddenMapTabItem(0,&stockItem)&&Directory_IsHiddenMapTabItem(0,find(&soloPicker,"ob_cmap_row_0")));
  assert(find(&privSettings,"ob_cmap_desc")->window.rect.y >= find(&privSettings,"ob_cmap_preview")->window.rect.y + find(&privSettings,"ob_cmap_preview")->window.rect.h);
  assert(Directory_HandleControllerKey(0,dc,&soloPicker,K_BUTTON_RSHLDR));
  assert(Directory_IsHiddenMapTabItem(0,&stockItem)&&!Directory_IsHiddenMapTabItem(0,find(&soloPicker,"ob_cmap_row_0")));
  press(find(&privSettings,"ob_map_tab_custom"));press(find(&privSettings,"ob_cmap_row_0"));
  assert(vars["ui_mapname"]=="zombie_marduk"&&vars["ui_load_level"]=="zombie_marduk");
  // ReopenHostAfterMapPicker keeps configuringHost intact even with main_online registered,
  // and custom maps + repeated host launches / error recovery keep START MATCH responsive.
  {
   menuDef_t mainDummy,errMenu;mainDummy.window.name="main";errMenu.window.name="error_popmenu";
   dc->Menus[dc->menuCount++]=&mainDummy;dc->Menus[dc->menuCount++]=&rootMenu;dc->Menus[dc->menuCount++]=&online;dc->Menus[dc->menuCount++]=&errMenu;
   choosingMap=true;press(find(&soloPicker,"ob_cmap_row_0"));
   assert(focused==host&&configuringHost&&selectedMap=="zombie_marduk");
   const size_t beforeCmds=commands.size();
   press(find(host,"directory_start"));
   assert(commands.size()==beforeCmds+1&&commands.back().find("map zombie_marduk\n")!=std::string::npos);
   Directory_MenuOpening(0,dc,&errMenu);
   assert(!startingHost&&runningHostMap.empty());
   press(find(&online,"directory_zombie_host"));
   assert(configuringHost&&Directory_StartHostMatch());
   vars["mapname"]="zombie_marduk";Directory_FrontendFrame();assert(!startingHost);
   vars["mapname"]="frontend";Directory_FrontendFrame();assert(vars["bo1_directory_publish"]=="0"&&runningHostMap.empty());
  }
  {
   char tag[36]{};
   Directory_SanitizeModTag("mods/Highschool of the Dead",tag,sizeof(tag));
   assert(std::string(tag)=="Highschool_of_the_Dead");
   fsDirs[dir("H/mods")]={"Battery/","Nova Six/","wds/"};
   fsDirs[dir("H/mods/Battery")]={"mod.kbz","zombie_battery.kbz"};
   fsDirs[dir("H/mods/Nova Six")]={"zombie_pentagon_patch.kbz"};
   fsDirs[dir("H/mods/wds")]={"mod.kbz"};
   vars["fs_game"]="mods/Battery";
   assert(!Directory_ActiveModEditsMap("zombie_theater")&&Directory_ActiveModEditsMap("zombie_battery"));
   vars["fs_game"]="mods/Nova Six";
   assert(!Directory_ActiveModEditsMap("zombie_theater")&&Directory_ActiveModEditsMap("zombie_pentagon"));
   vars["fs_game"]="mods/wds";
   assert(Directory_ActiveModEditsMap("zombie_theater"));
   vars["fs_game"]="";
   assert(!Directory_ActiveModEditsMap("zombie_theater"));
   char found[128]{};
   assert(Directory_FindInstalledModForServer("zombie_battery","",found,sizeof(found))&&std::string(found)=="Battery");
   assert(Directory_FindInstalledModForServer("zombie_pentagon","Nova_Six",found,sizeof(found))&&std::string(found)=="Nova Six");
   assert(!Directory_FindInstalledModForServer("zombie_missing","",found,sizeof(found)));
  }
  assert(Directory_HandleControllerKey(0,dc,&soloPicker,K_BUTTON_A));
  assert(commands.back().find("map zombie_marduk")!=std::string::npos);
  // No mods: still opens with UNMODDED BLACK OPS at row 0 and Back button.
  fsDirs.clear();vars["fs_game"]="";dc->menuCount=menus;press(row);custom=Menus_FindByName(dc,"openblops_custom_maps_menu");
  assert(custom&&dc->menuCount==menus+1&&find(custom,"custom_map_0")&&strstr(custom->onEvent->eventScript->action,"setFocus custom_map_0"));
  lifecycle(custom,"onESC");assert(!focused);
 }
 {
  for(const char *name:{browserName,hostName}){
   Menus_CloseAll(0,dc);Menus_OpenByName(0,dc,name);opened.clear();
   lifecycle(Menus_FindByName(dc,name),"onESC");
   assert((opened==std::vector<std::string>{"main","main_online","menu_xboxlive"}));
   assert((openStack==std::vector<std::string>{"main","main_online","menu_xboxlive"}));
  }
  // With the online menu still open under it, Back just closes the screen.
  opened.clear();Menus_OpenByName(0,dc,browserName);opened.clear();
  press(find(browser,"directory_back"));assert(opened.empty()&&dc->openMenuCount==3);
 }
 vars["bo1_directory_publish"]="1";startingHost=true;runningHostMap="zombie_theater";
 press(find(&rootMenu,"online_button1"));assert(vars["bo1_directory_publish"]=="0"&&!startingHost&&runningHostMap.empty());
 assert(scripts.back().find("next_menu_name menu_xboxlive")!=std::string::npos&&scripts.back().find("xsigninlive")==std::string::npos);
 vars["bo1_directory_publish"]="1";assert(!Directory_HandleMenuEvent(0,dc,&soloEntry,"action"));assert(vars["bo1_directory_publish"]=="0");
 // Frontend zone reload reinstalls independent controls and list state.
 dc->menuCount=1;assert(Directory_ZombiesPrepareMenus(dc));assert(dc->menuCount==4&&Menus_FindByName(dc,browserName)!=browser&&lb.special==9);
 // Pause menu as a non-host Zombies client: onlinegame/systemlinkparty read true so
 // the shipped menu hides Restart and shows the client Quit; never for the host.
 {menuDef_t paused;paused.window.name="pausedmenu";itemDef_s pausedItem;pausedItem.parent=&paused;
  menuDef_t other;other.window.name="main";itemDef_s otherItem;otherItem.parent=&other;
  vars["zombiemode"]="1";running.current.enabled=false;clientState=CA_CONNECTED;
  assert(Directory_ZombiesGuestMenuDvar(&pausedItem,"onlinegame")&&Directory_ZombiesGuestMenuDvar(&pausedItem,"systemlinkparty"));
  assert(!Directory_ZombiesGuestMenuDvar(&pausedItem,"sv_running")&&!Directory_ZombiesGuestMenuDvar(&otherItem,"onlinegame")&&!Directory_ZombiesGuestMenuDvar(nullptr,"onlinegame"));
  running.current.enabled=true;assert(!Directory_ZombiesGuestMenuDvar(&pausedItem,"onlinegame"));
  running.current.enabled=false;clientState=CA_CONNECTING;assert(!Directory_ZombiesGuestMenuDvar(&pausedItem,"onlinegame"));
  clientState=CA_CONNECTED;vars["zombiemode"]="0";assert(!Directory_ZombiesGuestMenuDvar(&pausedItem,"onlinegame"));
  running.current.enabled=true;clientState=CA_DISCONNECTED;}
 puts("PASS: non-host Zombies pause menu reads onlinegame/systemlinkparty as set; host and other menus unchanged");
 puts("PASS: native Zombies browser/host captions, MODS row/scan/load, CUSTOM MAPS tabs, Back menu-stack rebuild, rows, sorting/join/refresh, password events, private UI state, map selection/cancel, validated co-op launch, capacity and publication lifecycle");
}
'''
for name, extra in [('pc-zombies', ['KISAK_EXPERIMENTAL_SPLITSCREEN']),
                    ('nx-zombies', ['KISAK_NX', 'KISAK_EXPERIMENTAL_SPLITSCREEN'])]:
    cpp = out / (name + '.cpp')
    exe = cpp.with_suffix('.exe')
    cpp.write_text(code)
    subprocess.run([a.compiler, '-std=c++17', '-Wall', '-Wextra', '-Werror',
                    '-DOPENBLOPS_NO_STEAM_AUTH', '-DKISAK_SP', *['-D' + x for x in extra],
                    '-I' + str(root / 'src'), str(cpp),
                    str(root / 'src/openblops_directory/directory_protocol.cpp'), '-o', str(exe)], check=True, env=env)
    subprocess.run([str(exe)], check=True, env=env)

ui_shared = (root / 'src/ui/ui_shared.cpp').read_text()
focus_start = ui_shared[ui_shared.index('UI_NX_FocusServerBrowserStart(int localClientNum, UiContext *dc, menuDef_t *menu)\n{'):]
focus_start = focus_start[:focus_start.index('\n}')]
assert 'ServerBrowserRegion::Servers' in focus_start
assert focus_start.index('ServerBrowserRegion::Servers') < focus_start.index('UI_NX_FocusServerBrowserColumns')
assert 'UI_NX_SelectListBoxEdge(localClientNum, dc, browser, false)' in focus_start

dir_engine = (root / 'src/openblops_directory/directory_engine.cpp').read_text()
assert 'PendingJoinStage::AwaitFrontend' in dir_engine
assert 'PendingJoinStage::Refreshing' in dir_engine
assert 'pendingJoinFrontendReadyAt' in dir_engine
