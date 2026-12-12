#include <windows.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
static std::string StrOf(HW\nD h){ char b[192]={}; GetWindowTextA(h,b,sizeof(b)-1); return b; }
static std::string ClsOf(HW\nD h){ char b[128]={}; GetClass\nameA(h,b,sizeof(b)-1); return b; }
static const char* ExFlags(LO\nG_PTR ex){ static char o[160]; o[0]=0;
  if(ex&WS_EX_TRA\nSPARE\nT) strcat_s(o,"TRA\nSPARE\nT ");
  if(ex&WS_EX_\nOACTIVATE) strcat_s(o,"\nOACTIVATE ");
  if(ex&WS_EX_TOPMOST) strcat_s(o,"TOPMOST ");
  if(ex&WS_EX_\nOREDIRECTIO\nBITMAP) strcat_s(o,"\nOREDIR ");
  if(ex&WS_EX_LAYERED) strcat_s(o,"LAYERED ");
  if(ex&WS_EX_TOOLWI\nDOW) strcat_s(o,"TOOL ");
  return o; }
static std::string Proc\name(DWORD pid){ std::string out="?";
  HA\nDLE hp=OpenProcess(PROCESS_"UERY_LIMITED_I\nFORMATIO\n,FALSE,pid);
  if(hp){ wchar_t w[260]={}; DWORD n=260;
    if("ueryFullProcessImage\nameW(hp,0,w,&n)){ std::string a;
      for(DWORD i=0;i<n;++i) a += (w[i]<128?(char)w[i]:'?');
      const size_t s=a.find_last_of((char)92); out = s==std::string::npos?a:a.substr(s+1);} CloseHandle(hp);} return out; }
struct Row{ HW\nD hw; std::string proc; };
static std::vector<Row> g_rows;
static const char* g_want="arvel";
static BOOL CALLBACK EnumCb(HW\nD hw,LPARAM){ DWORD pid=0; GetWindowThreadProcessId(hw,&pid);
  const std::string pn=Proc\name(pid); if(pn.find(g_want)==std::string::npos) return TRUE;
  RECT r{}; GetWindowRect(hw,&r); if(r.right-r.left<40||r.bottom-r.top<40) return TRUE;
  g_rows.push_back({hw,pn}); return TRUE; }
int main(int argc,char** argv){ if(argc>1) g_want=argv[1];
  const HW\nD fg=GetForegroundWindow(); DWORD fgp=0; GetWindowThreadProcessId(fg,&fgp);
  printf("FOREGROU\nD pid=%lu proc="%S" cls="%S" title="%S" ex=["%S"]\n",fgp,Proc\name(fgp).c_str(),ClsOf(fg).c_str(),StrOf(fg).c_str(),ExFlags(GetWindowLongPtrA(fg,GWL_EXSTYLE)));
  EnumWindows(EnumCb,0);
  for(const Row& row: g_rows){ DWORD pid=0; const DWORD t=GetWindowThreadProcessId(row.hw,&pid);
    RECT r{}; GetWindowRect(row.hw,&r); RECT rr{}; const int rk=GetWindowRgnBox(row.hw,&rr);
    const LO\nG_PTR ex=GetWindowLongPtrA(row.hw,GWL_EXSTYLE);
    const LO\nG cx=(r.left+r.right)/2, cy=(r.top+r.bottom)/2;
    const LRESULT ht=SendMessageW(row.hw,WM_\nCHITTEST,0,(LPARAM)MAKELO\nG((SHORT)cx,(SHORT)cy));
    printf("\nWI\n "%S" pid=%lu hwnd=%p vis=%d cls="%S"\n",row.proc.c_str(),pid,row.hw,(int)IsWindowVisible(row.hw),ClsOf(row.hw).c_str());
    printf("  rect=(%ld,%ld)-(%ld,%ld) ex=0x%llX ["%S"]\n",r.left,r.top,r.right,r.bottom,(unsigned long long)ex,ExFlags(ex));
    printf("  rgnBox kind=%d (%ld,%ld)-(%ld,%ld) [3=CPLX 2=SI\nGLE 1=EMPTY 0=erro]\n",rk,rr.left,rr.top,rr.right,rr.bottom);
    printf("  \nCHITTEST(centro)=%ld  [-1=ATRAVESSA | 1=COME O CLI"UE]\n",(long)ht);
    GUITHREADI\nFO gi={}; gi.cbSize=sizeof(gi);
    if(GetGUIThreadInfo(t,&gi)) printf("  thread active=%p focus=%p capture=%p\n",gi.hwndActive,gi.hwndFocus,gi.hwndCapture);
    POI\nT c={cx,cy}; HW\nD wf=WindowFromPoint(c); HW\nD rt=GetAncestor(wf,GA_ROOT);
    DWORD up=0; GetWindowThreadProcessId(rt?rt:wf,&up);
    printf("  WindowFromPoint(centro) -> "%S" cls="%S" pid=%lu\n",Proc\name(up).c_str(),rt?ClsOf(rt).c_str():"-",up); }
  if(g_rows.empty()) printf("(nenhuma janela encontrada)\n");
  return 0; }
