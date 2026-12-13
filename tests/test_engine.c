#include "../src/engine.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static Engine E; static Config C, C2; static long long T; static char L[400000]; static size_t Ln;
static int shown[NCODES];  /* what the "game" currently believes is down, from our output */
static int mv_n, mv_x, mv_y, px_on, px_calls, px_x=10, px_y=20;
static int mock(void*ctx,const Term*t,int*fx,int*fy){ (void)ctx; px_calls++; if(!px_on) return 0; *fx=t->x+px_x; *fy=t->y+px_y; return 1; }
static void drain(void){ for(int i=0;i<E.qn;i++){ int k=E.q[i].code,d=E.q[i].down;
  if(k==CODE_MOVE){ mv_n++; mv_x=E.q[i].x; mv_y=E.q[i].y; if(Ln<sizeof L-32) Ln+=sprintf(L+Ln,"M "); continue; }
  assert(k>0&&k<NCODES); shown[k]=d; if(Ln<sizeof L-32) Ln+=sprintf(L+Ln,"%d%c ",k,d?'d':'u'); } E.qn=0; }
static void run(int ms){ for(int i=0;i<ms;i++){ engine_tick(&E,T); drain(); T++; } }
static int in(int c,int d){ int r=engine_input(&E,c,d,T); if(!d&&!r) shown[c]=0; drain(); return r; }
static int tap(int c){ int r=in(c,1); in(c,0); return r; }
static void focus(int p){ engine_set_profile(&E,p,T); drain(); }
static void apply(void){ engine_apply(&E,&C,T); drain(); }
static void clr(void){ L[0]=0; Ln=0; }
static int count(const char*s){int n=0;for(char*p=L;(p=strstr(p,s));p++){ if(p==L||p[-1]==' ') n++; }return n;}
static Combo K(int a){ Combo c={1,{a}}; if(!a)c.n=0; return c; }
static Combo K2(int a,int b){ Combo c={2,{a,b}}; return c; }
/* profile 0: General (default, empty). profile 1: game. */
static Chain *add(int p,const char*name,Combo trig,int mode){ Profile*f=&C.profiles[p]; Chain*h=&f->chains[f->nchains++]; chain_init(&C,h,name); h->trigger=trig; h->mode=mode; return h; }
static void step(Chain*h,int a,int k,int hold,int delay){ Step s; memset(&s,0,sizeof s); s.action=a; s.key=k; s.hold_ms=hold; s.delay_ms=delay; h->steps[h->nsteps++]=s; }
static Step*ctl(Chain*h,int a){ Step*s=&h->steps[h->nsteps++]; step_init(s,a); s->delay_ms=0; return s; }
static void tkey(Term*t,int key,int neg){ memset(t,0,sizeof *t); t->type=T_KEY; t->key=key; t->neg=neg; }
static void reset(void){ engine_init(&E); E.sample=mock; px_on=0; mv_n=0; config_default(&C); C.profiles[1].nchains=0; T=1000; clr(); memset(shown,0,sizeof shown); }
static void start(void){ apply(); focus(1); }
static int running(int i){ return E.run[1][i].running; }
static void all_up(void){ for(int k=0;k<256;k++){ assert(!E.refs[k]); assert(!shown[k]); } }
enum { Q='Q', W='W', X='X', M4=5, M5=6, LB=1, RB=2, LS=0xA0, RS=0xA1, LC=0xA2, LA=0xA4, ENTER=13, ESC=27, F8=0x77, TIL=0xC0, TKEY='T' };

static void basics(void){
  reset(); Chain*h=add(1,"spam",K(M4),MODE_HOLD); step(h,ACT_TAP,LB,50,100); apply();
  assert(!in(M4,1)); run(300); assert(!L[0]); in(M4,0);                       /* nothing focused */
  focus(1); assert(in(M4,1)); run(1500); assert(count("1d ")==10); assert(in(M4,0)); drain(); clr(); run(500); assert(!L[0]); all_up();
  in(M4,1); run(10); assert(in(M4,1)); clr(); in(M4,0); assert(count("1u ")==1); all_up();
  /* toggle and counted modes */
  h->mode=MODE_TOGGLE; apply(); tap(M4); run(300); assert(running(0)); tap(M4); assert(!running(0)); all_up();
  h->mode=MODE_COUNT; h->repeat=3; apply(); clr(); tap(M4); run(440); assert(running(0)); run(100); assert(!running(0)&&count("1d ")==3&&count("1u ")==3);
  h->nsteps=0; step(h,ACT_DOWN,'A',0,500); h->repeat=1; apply(); tap(M4); run(400); assert(E.refs['A']); run(200); all_up();
}
static void combos(void){
  reset(); Chain*a=add(1,"q",K(Q),MODE_HOLD); step(a,ACT_DOWN,'A',0,10); step(a,ACT_WAIT,0,0,1000);
  Chain*b=add(1,"cq",K2(KC_CTRL,Q),MODE_HOLD); step(b,ACT_DOWN,'B',0,10); step(b,ACT_WAIT,0,0,1000); start();
  assert(in(Q,1)); run(5); assert(running(0)&&!running(1)); in(Q,0); all_up();
  assert(!in(LC,1)); assert(in(Q,1)); run(5); assert(!running(0)&&running(1)&&E.refs['B']);        /* more keys wins */
  in(LC,0); assert(!running(1)); all_up(); assert(in(Q,0));                                      /* releasing any key ends a hold */
  in(0xA3,1); in(Q,1); assert(running(1)); in(Q,0); in(0xA3,0); all_up();                         /* right ctrl works too */
  in(Q,1); in(LC,1); assert(running(0)&&!running(1)); in(Q,0); in(LC,0);                           /* order matters */
  in(LS,1); in(Q,1); assert(running(0)); in(Q,0); in(LS,0);                                        /* extra keys are ignored */
  /* either shift keeps a generic combo alive */
  b->trigger=K2(KC_SHIFT,Q); apply(); in(LS,1); in(RS,1); in(Q,1); in(LS,0); assert(running(1)); in(RS,0); assert(!running(1)); in(Q,0); all_up();
  /* two chains on one trigger both run */
  b->trigger=K(Q); apply(); in(Q,1); run(20); assert(running(0)&&running(1)); in(Q,0); all_up();
}
static void stop_key(void){
  reset(); Chain*h=add(1,"walk",K(X),MODE_TOGGLE); h->stop=K(W); step(h,ACT_DOWN,W,0,100); start();
  tap(X); run(50); assert(running(0)&&shown[W]); clr();
  assert(!in(W,1)); run(5); assert(!running(0)); assert(count("87u ")==0);       /* user's own W stays down */
  assert(!E.refs[W]); in(W,0);
  assert(!tap(W)&&!running(0));                                                  /* off key never starts it */
  tap(X); run(50); assert(running(0)); tap(X); assert(!running(0)&&!shown[W]);   /* main key still toggles */
  tap(X); run(5); in(LS,1); tap(W); in(LS,0); assert(!running(0));
  memset(shown,0,sizeof shown);
  /* tapping a key that a chain holds does not cancel the hold */
  h->stop=K(0); apply(); tap(X); run(20); tap(W); assert(running(0)&&shown[W]); tap(X); assert(!shown[W]); h->stop=K(W); apply();
  /* master off while the user holds the same key does not lift it */
  tap(X); run(5); E.phys[W]=1; clr(); tap(F8); assert(count("87u ")==0); E.phys[W]=0; tap(F8);
}
static void chat(void){
  reset(); Chain*h=add(1,"walk",K(X),MODE_TOGGLE); step(h,ACT_DOWN,W,0,100);
  Chain*s=add(1,"spam",K(M4),MODE_HOLD); step(s,ACT_TAP,LB,50,50); start();
  tap(X); run(50); assert(shown[W]);
  assert(!in(ENTER,1)); drain(); assert(!shown[W]&&E.live<0&&running(0)); in(ENTER,0); run(1000); assert(E.chat[1].open);
  clr(); assert(!tap(X)); assert(!tap(M4)); assert(!tap(W)); run(500); assert(!L[0]&&running(0)&&!running(1));  /* typing */
  in(ENTER,1); run(500); assert(E.live<0); in(ENTER,0); run(CHAT_RESUME_MS-5); assert(E.live<0); run(10); assert(E.live==1&&shown[W]);
  tap(ENTER); assert(!shown[W]); tap(ESC); run(200); assert(shown[W]);
  tap(ENTER); tap(ENTER); tap(ENTER); run(300); assert(E.chat[1].open);            /* reopened quickly */
  tap(ESC); run(200); assert(!E.chat[1].open);
  in(LA,1); tap(ENTER); in(LA,0); assert(!E.chat[1].open);                          /* Alt+Enter */
  in(LS,1); tap(ENTER); in(LS,0); assert(E.chat[1].open); tap(ENTER); run(200);     /* Shift+Enter = chat */
  /* hold chain: pauses in chat, resumes only if still held */
  tap(X); in(M4,1); run(20); tap(ENTER); assert(running(1)); in(M4,0); assert(!running(1)); tap(ESC); run(200); all_up();
  /* panel and on/off key still work while typing */
  tap(ENTER); assert(in(TIL,1)); assert(E.panel&&E.panel_profile==1); in(TIL,0); assert(!E.panel&&E.chat[1].open);
  assert(in(F8,1)); in(F8,0); assert(!E.enabled&&!E.chat[1].open); tap(F8); assert(E.live==1);
  /* custom open key: pressing it again while typing does not resume */
  C.profiles[1].chat=K(TKEY); apply(); tap(X); run(20); tap(TKEY); tap(TKEY); run(300); assert(E.chat[1].open); tap(ENTER); run(200); assert(!E.chat[1].open&&shown[W]);
  tap(ENTER); assert(!E.chat[1].open);
  tap(TKEY); C.profiles[1].chat_on=0; apply(); assert(!E.chat[1].open&&shown[W]); tap(TKEY); assert(E.live==1);
  tap(X); all_up();
}
static void profiles(void){
  reset(); Chain*h=add(1,"walk",K(X),MODE_TOGGLE); step(h,ACT_DOWN,W,0,100);
  Chain*g=add(0,"gen",K(X),MODE_TOGGLE); step(g,ACT_DOWN,'G',0,100); start();
  assert(config_profile_for(&C,"Vermintide2.exe")==1&&config_profile_for(&C,"notepad.exe")==0);
  C.app.default_id=C.profiles[1].id; assert(config_profile_for(&C,"notepad.exe")==1); C.app.default_id=C.profiles[0].id;
  tap(X); run(50); assert(shown[W]&&!shown['G']);
  focus(0); assert(!shown[W]&&running(0)); tap(X); run(50); assert(shown['G']&&!shown[W]);
  focus(1); assert(shown[W]&&!shown['G']); focus(-1); assert(!shown[W]&&!shown['G']); run(500); all_up();
  focus(1); tap(X); focus(0); tap(X); all_up();
}
static void panel(void){
  reset(); Chain*h=add(1,"walk",K(X),MODE_TOGGLE); step(h,ACT_DOWN,W,0,100); start();
  focus(0); assert(!tap(TIL)&&!E.panel);                 /* empty profile: key is left alone */
  focus(1); tap(X); run(20); assert(in(TIL,1)); drain(); assert(E.panel&&!shown[W]); focus(-1); assert(E.panel_profile==1);
  assert(!tap(LB)); assert(in(TIL,1)); assert(E.panel); assert(in(TIL,0)); assert(!E.panel); focus(1); assert(shown[W]);
  C.app.panel_toggle=1; apply(); assert(shown[W]); tap(TIL); focus(-1); assert(E.panel); tap(TIL); assert(!E.panel); focus(1);
  tap(TIL); focus(-1); assert(in(ESC,1)); in(ESC,0); assert(!E.panel); focus(1);
  /* switching a different chain off in the panel keeps this one running */
  Chain*o=add(1,"other",K(M4),MODE_HOLD); step(o,ACT_TAP,LB,50,50); apply(); tap(TIL); focus(-1);
  o->enabled=0; apply(); assert(running(0)); h->enabled=0; apply(); assert(!running(0)); tap(TIL); focus(1); all_up();
  tap(TIL); assert(E.panel); engine_set_enabled(&E,0,T); engine_panel_close(&E,T); assert(tap(TIL)); assert(E.panel);  /* reachable while off */
}
static void editing(void){
  reset(); Chain*a=add(1,"a",K(X),MODE_TOGGLE); step(a,ACT_DOWN,'A',0,100);
  Chain*b=add(1,"b",K(Q),MODE_TOGGLE); step(b,ACT_DOWN,'B',0,100); start(); tap(X); tap(Q); run(20);
  clr(); strcpy(C.profiles[1].chains[0].name,"renamed"); apply(); assert(!L[0]&&running(0)&&running(1));
  C.profiles[1].chains[1].steps[0].delay_ms=5; apply(); assert(running(0)&&!running(1)&&shown['A']&&!shown['B']);
  /* reordering and deleting follow the chain, not its position */
  tap(Q); run(20); Chain t=C.profiles[1].chains[0]; C.profiles[1].chains[0]=C.profiles[1].chains[1]; C.profiles[1].chains[1]=t; apply(); assert(running(0)&&running(1)&&shown['A']&&shown['B']);
  C.profiles[1].chains[0]=C.profiles[1].chains[1]; C.profiles[1].nchains=1; apply(); assert(running(0)&&shown['A']&&!shown['B']);
  /* removing an earlier profile keeps the running one */
  memmove(&C.profiles[0],&C.profiles[1],sizeof(Profile)); C.nprofiles=1; apply(); assert(E.live==0&&E.run[0][0].running&&shown['A']);
  C.nprofiles=0; apply(); assert(E.live<0); all_up();
}
static void shared_and_many(void){
  reset(); for(int i=0;i<10;i++){ Chain*h=add(1,"m",K('0'+i),MODE_HOLD); step(h,ACT_DOWN,'A'+2*i,0,1); step(h,ACT_DOWN,'B'+2*i,0,1); step(h,ACT_WAIT,0,0,1000); } start();
  for(int i=0;i<10;i++){ assert(in('0'+i,1)); }
  run(50); assert(engine_running(&E,1)==10);
  in('3',0); assert(engine_running(&E,1)==9&&!E.refs['G']&&E.refs['A']); for(int i=0;i<10;i++) in('0'+i,0); all_up();
}

static void structure(void){
  /* move */
  reset(); Chain*h=add(1,"m",K(M4),MODE_COUNT); h->repeat=1; Step*m=ctl(h,ACT_MOVE); m->x=100; m->y=-50; m->delay_ms=20; step(h,ACT_TAP,LB,10,10); start();
  tap(M4); run(100); assert(mv_n==1&&mv_x==100&&mv_y==-50&&count("1d ")==1&&!running(0)); all_up();
  /* wait for a pixel, then click where it was found */
  reset(); h=add(1,"p",K(M4),MODE_COUNT); h->repeat=1; Step*p=ctl(h,ACT_PIXEL); p->timeout_ms=500; p->on_timeout=TO_STOP; p->delay_ms=5;
  m=ctl(h,ACT_MOVE); m->flag=1; m->delay_ms=5; step(h,ACT_TAP,LB,10,10); start();
  tap(M4); run(300); assert(running(0)&&!mv_n&&!L[0]); px_on=1; run(40); assert(mv_n==1&&mv_x==px_x&&mv_y==px_y&&count("1d ")==1); run(50); assert(!running(0));
  /* timeouts: stop / skip / forever */
  px_on=0; clr(); tap(M4); run(400); assert(running(0)); run(200); assert(!running(0)&&!L[0]);               /* stop the chain */
  p->on_timeout=TO_SKIP; apply(); clr(); tap(M4); run(700); assert(count("1d ")==1&&mv_n==1); assert(!running(0));   /* skipped; nothing found, so no move */
  p->on_timeout=TO_FOREVER; apply(); tap(M4); run(20000); assert(running(0)); px_on=1; run(60); assert(!running(0)); px_on=0;
  /* time spent in chat or with another window focused does not count towards the timeout */
  p->on_timeout=TO_STOP; apply(); clr(); tap(M4); run(300); focus(-1); run(5000); focus(1); run(100); assert(running(0)); run(250); assert(!running(0)&&!L[0]);
  /* a pixel that must be gone */
  p->term[0].neg=1; apply(); px_on=1; tap(M4); run(100); assert(running(0)); px_on=0; run(40); assert(!running(0)&&count("1d ")==1);
  /* polling is not faster than asked */
  p->term[0].neg=0; p->hold_ms=50; p->timeout_ms=1000; px_on=0; apply(); tap(M4); px_calls=0; run(500); assert(px_calls>=9&&px_calls<=11); engine_stop_all(&E); drain();

  /* if / else */
  reset(); h=add(1,"i",K(M4),MODE_COUNT); h->repeat=1; Step*i=ctl(h,ACT_IF); tkey(&i->term[0],Q,0); step(h,ACT_TAP,'A',5,5); ctl(h,ACT_ELSE); step(h,ACT_TAP,'B',5,5); ctl(h,ACT_END); step(h,ACT_TAP,'C',5,5); start();
  tap(M4); run(100); assert(count("66d ")==1&&count("65d ")==0&&count("67d ")==1&&!running(0));
  clr(); in(Q,1); tap(M4); run(100); assert(count("65d ")==1&&count("66d ")==0&&count("67d ")==1); in(Q,0); all_up();
  /* no else, and AND / OR / NOT */
  h->nsteps=0; i=ctl(h,ACT_IF); tkey(&i->term[0],Q,0); tkey(&i->term[1],W,1); step(h,ACT_TAP,'A',5,5); ctl(h,ACT_END); apply();
  clr(); in(Q,1); tap(M4); run(40); assert(count("65d ")==1); in(Q,1); in(W,1); clr(); tap(M4); run(40); assert(!L[0]); in(Q,0); in(W,0);
  i->op=OP_OR; apply(); in(W,1); in(Q,0); clr(); tap(M4); run(40); assert(!count("65d ")); in(W,0); tkey(&i->term[1],W,0); apply(); in(W,1); tap(M4); run(40); assert(count("65d ")==1); in(W,0);
  /* while: loops as long as the key is held */
  reset(); h=add(1,"w",K(M4),MODE_TOGGLE); Step*w=ctl(h,ACT_WHILE); tkey(&w->term[0],Q,0); step(h,ACT_TAP,'A',5,5); ctl(h,ACT_END); step(h,ACT_TAP,'B',5,5); start();
  tap(M4); run(60); assert(count("66d ")>=2&&!count("65d ")); in(Q,1); clr(); run(100); assert(count("65d ")>=8&&!count("66d ")); in(Q,0); clr(); run(40); assert(count("65d ")==0&&count("66d ")>=1); tap(M4); all_up();
  /* an empty loop never freezes the engine and costs at most one test per ms */
  h->nsteps=0; w=ctl(h,ACT_WHILE); tkey(&w->term[0],Q,0); ctl(h,ACT_END); apply(); in(Q,1); tap(M4); px_calls=0; run(100); assert(running(0)); in(Q,0); run(5); assert(running(0)); tap(M4); assert(!running(0));
  /* repeat, nested repeat, loop counter in count mode */
  reset(); h=add(1,"r",K(M4),MODE_COUNT); h->repeat=2; Step*r=ctl(h,ACT_REPEAT); r->x=3; step(h,ACT_TAP,'A',2,2); ctl(h,ACT_END); step(h,ACT_TAP,'B',2,2); start();
  tap(M4); run(300); assert(count("65d ")==6&&count("66d ")==2&&!running(0)); all_up();
  h->nsteps=0; r=ctl(h,ACT_REPEAT); r->x=2; Step*r2=ctl(h,ACT_REPEAT); r2->x=3; step(h,ACT_TAP,'A',2,2); ctl(h,ACT_END); step(h,ACT_TAP,'B',2,2); ctl(h,ACT_END); h->repeat=1; apply();
  clr(); tap(M4); run(300); assert(count("65d ")==6&&count("66d ")==2&&!running(0));
  /* pass counter */
  h->nsteps=0; h->mode=MODE_COUNT; h->repeat=4; i=ctl(h,ACT_IF); memset(&i->term[0],0,sizeof(Term)); i->term[0].type=T_PASS; i->term[0].key=2; step(h,ACT_TAP,'B',2,2); ctl(h,ACT_ELSE); step(h,ACT_TAP,'A',2,2); ctl(h,ACT_END); apply();
  clr(); tap(M4); run(200); assert(count("65d ")==2&&count("66d ")==2&&!running(0));
  /* another chain running */
  reset(); Chain*bg=add(1,"bg",K(X),MODE_TOGGLE); step(bg,ACT_WAIT,0,0,1000); h=add(1,"c",K(M4),MODE_COUNT); h->repeat=1; i=ctl(h,ACT_IF); memset(&i->term[0],0,sizeof(Term)); i->term[0].type=T_CHAIN; i->term[0].key=(int)bg->id; step(h,ACT_TAP,'A',2,2); ctl(h,ACT_END); start();
  tap(M4); run(30); assert(!count("65d ")); tap(X); tap(M4); run(30); assert(count("65d ")==1); tap(X); all_up();
  /* broken structure never hangs or crashes: unclosed blocks, stray ELSE / END */
  reset(); h=add(1,"b",K(M4),MODE_COUNT); h->repeat=3; ctl(h,ACT_END); ctl(h,ACT_ELSE); step(h,ACT_TAP,'A',2,2); i=ctl(h,ACT_IF); step(h,ACT_TAP,'B',2,2); ctl(h,ACT_ELSE); step(h,ACT_TAP,'C',2,2); start();
  tap(M4); run(200); assert(!running(0)&&count("65d ")==3&&!count("66d ")&&count("67d ")==3);
  /* structure helpers */
  reset(); h=add(1,"s",K(M4),MODE_COUNT); ctl(h,ACT_IF); ctl(h,ACT_WHILE); step(h,ACT_WAIT,0,0,1); ctl(h,ACT_END); ctl(h,ACT_ELSE); ctl(h,ACT_REPEAT); ctl(h,ACT_END); ctl(h,ACT_END);
  int els; assert(step_block_end(h,0,&els)==7&&els==4&&step_block_end(h,1,NULL)==3&&step_opener(h,3)==1&&step_opener(h,4)==0&&step_opener(h,7)==0&&step_opener(h,0)==-1);
  assert(step_depth(h,0)==0&&step_depth(h,1)==1&&step_depth(h,2)==2&&step_depth(h,3)==1&&step_depth(h,4)==0&&step_depth(h,5)==1&&step_depth(h,6)==1&&step_depth(h,7)==0);
  /* edits to the new fields restart a running chain, edits to its name do not */
  reset(); h=add(1,"e",K(X),MODE_TOGGLE); i=ctl(h,ACT_WHILE); tkey(&i->term[0],Q,0); step(h,ACT_WAIT,0,0,10); ctl(h,ACT_END); start(); in(Q,1); tap(X); run(20); assert(running(0));
  strcpy(h->name,"x"); apply(); assert(running(0)); i->term[0].neg=1; apply(); assert(!running(0)); in(Q,0); all_up();
}
static void numerals_and_files(void){
  reset(); add(1,"a",K(Q),0); add(1,"b",K(X),0); add(1,"c",K(Q),0); add(1,"d",K2(KC_CTRL,Q),0); add(1,"e",K(X),0); add(1,"f",K(0),0); add(1,"g",K(0),0);
  int n[MAX_CHAINS]; chain_numerals(&C.profiles[1],n); assert(n[0]==1&&n[2]==1&&n[1]==2&&n[4]==2&&!n[3]&&!n[5]&&!n[6]);
  C.profiles[1].chains[2].enabled=0; chain_numerals(&C.profiles[1],n); assert(!n[0]&&!n[2]&&n[1]==1);
  char r[16]; roman(1,r,16); assert(!strcmp(r,"I")); roman(4,r,16); assert(!strcmp(r,"IV")); roman(64,r,16); assert(!strcmp(r,"LXIV")); roman(38,r,4); assert(strlen(r)<4);
  /* round trip */
  C.profiles[1].chains[0].stop=K2(KC_SHIFT,W); step(&C.profiles[1].chains[0],ACT_TAP,LB,50,2500); C.profiles[1].chains[0].steps[0].units=UNIT_DELAY_S;
  { Chain*z=&C.profiles[1].chains[0]; Step*q=ctl(z,ACT_PIXEL); q->timeout_ms=1234; q->on_timeout=TO_SKIP; q->units=UNIT_TIMEOUT_S; q->term[0].tol=7; q->term[0].radius=12; q->term[0].x=-1920; q->term[0].y=44; q->term[0].color=0xABCDEF; q->term[0].neg=1;
    q=ctl(z,ACT_IF); q->op=OP_OR; tkey(&q->term[0],Q,1); q->term[1].type=T_CHAIN; q->term[1].key=(int)z->id; q=ctl(z,ACT_REPEAT); q->x=7; q=ctl(z,ACT_MOVE); q->x=-5; q->y=900; q->flag=1; ctl(z,ACT_END); }
  C.app.list_scale=180; C.app.panel_toggle=1; C.app.list_idle=30; C.app.list_placed=1; C.app.list_x=-300; C.app.list_y=40; strcpy(C.profiles[0].name,"My  General =x");
  size_t len=config_write(&C,NULL,0); char*b=malloc(len+1); assert(config_write(&C,b,len+1)==len);
  int imp; assert(config_read(&C2,b,&imp)&&!imp); assert(!memcmp(&C,&C2,offsetof(Config,profiles)+C.nprofiles*sizeof(Profile))); free(b);
  assert(!config_read(&C2,"junk",&imp)); assert(!config_read(&C2,"MACRO 2\n",&imp));
  assert(config_read(&C2,"MACRO 2\nprofile=3 a\nchain=3 1 0 1 1 x\nchain=3 1 0 1 1 y\nprofile=3 b\n",&imp));
  assert(C2.profiles[0].id!=C2.profiles[1].id&&C2.profiles[0].chains[0].id!=C2.profiles[0].chains[1].id&&C2.app.default_id==3&&C2.app.panel.key[0]==TIL);
  /* v0.2 import */
  assert(config_read(&C2,"MACRO 1\r\ntarget=vermintide2.exe;vermintide2_dx12.exe\r\nmaster=120\r\nchain=1 5 0 1 1 Old one\r\nstep=0 1 30 2000\r\nchain=0 0 1 4 0 \r\nstep=3 0 0 10 2\r\n",&imp)&&imp);
  Profile*p=&C2.profiles[1]; assert(C2.nprofiles==2&&C2.app.default_id==C2.profiles[0].id&&!C2.profiles[0].nchains&&!strcmp(p->name,"Vermintide 2"));
  assert(C2.app.master.key[0]==120&&p->nchains==2&&!strcmp(p->chains[0].name,"Old one")&&p->chains[0].trigger.key[0]==5&&p->chains[0].steps[0].hold_ms==30&&p->chains[1].steps[0].units==2&&!p->chains[1].trigger.n&&p->chat_on&&p->chat.key[0]==ENTER);
  assert(config_read(&C2,"MACRO 1\ntarget=Game.exe\n",&imp)&&!strcmp(C2.profiles[1].name,"Game"));
  config_default(&C2); assert(C2.profiles[1].chains[0].steps[0].hold_ms==50&&!C2.profiles[0].nchains);
  assert(target_matches(" a.exe ; b.exe ","B.exe")&&!target_matches("","a")&&!target_matches("ab.exe","b.exe"));
}
/* Random input, focus changes and edits must never leave a key stuck. */
static void fuzz(void){
  int keys[]={Q,W,X,M4,M5,LB,LS,LC,LA,ENTER,ESC,F8,TIL,TKEY,0x100};
  for(int seed=0;seed<150;seed++){ srand(seed); reset();
    for(int p=0;p<2;p++) for(int i=0;i<6;i++){ Chain*h=add(p,"z",rand()%3?K(keys[rand()%15]):K2(KC_SHIFT,keys[rand()%15]),rand()%3); if(rand()%2)h->stop=K(keys[rand()%15]); h->block=rand()%2; h->repeat=1+rand()%3;
      int ns=1+rand()%6; for(int s=0;s<ns;s++){ step(h,rand()%ACT_TOTAL,rand()%2?keys[rand()%15]:'A'+rand()%5,rand()%20,rand()%30); Step*q=&h->steps[h->nsteps-1]; q->x=1+rand()%3; q->timeout_ms=rand()%100; q->on_timeout=rand()%3; q->op=rand()%2; q->flag=rand()%2;
        for(int t=0;t<2;t++){ q->term[t].type=rand()%T_TOTAL; q->term[t].neg=rand()%2; q->term[t].key=q->term[t].type==T_KEY?keys[rand()%15]:q->term[t].type==T_CHAIN?(int)h->id:rand()%3; } } }
    C.app.panel_toggle=rand()%2; start();
    for(int op=0;op<1500;op++){ int r=rand()%100, k=keys[rand()%15];
      if(r<50){ if(k==0x100){in(k,1);in(k,0);} else in(k,rand()%2);} else if(r<75) run(rand()%40); else if(r<82) focus(rand()%3-1);
      else if(r<86){ Profile*f=&C.profiles[rand()%C.nprofiles]; if(f->nchains){ Chain*h=&f->chains[rand()%f->nchains]; if(rand()%2)h->enabled^=1; else if(h->nsteps) h->steps[0].delay_ms=rand()%20; } apply(); }
      else if(r<88){ engine_set_suspended(&E,rand()%4==0,T); drain(); } else if(r<89){ engine_panel_close(&E,T); drain(); px_on=rand()%2; }
      else if(r<90){ engine_chat_resume(&E,rand()%2,T); drain(); } else run(1);
      /* reference counts always equal what the live profile's chains hold */
      for(int c=1;c<256;c++){ int h=0; if(E.live>=0) for(int i=0;i<MAX_CHAINS;i++) h+=E.run[E.live][i].running&&E.run[E.live][i].held[c]; assert(E.refs[c]==h); if(h) assert(shown[c]); }
      assert(E.qn==0); }
    for(int k=0;k<15;k++){ in(keys[k],0); }
    engine_stop_all(&E); drain(); all_up();
  }
  static char junk[4000]; srand(7); for(int i=0;i<3000;i++){ int n=rand()%3900; strcpy(junk,rand()%2?"MACRO 2\nprofile=1 a\nchain=2 1 0 1 1 n\n":"MACRO 1\n"); int s=strlen(junk);
    const char*w[]={"step=","chain=","profile=","trigger=","chat=","list_pos=","\n"," ","-1","999999999999","=","default="}; while(s<n){ const char*x=w[rand()%12]; if(rand()%3){ s+=sprintf(junk+s,"%s",x);} else junk[s++]=1+rand()%255; } junk[s]=0; int imp; if(config_read(&C2,junk,&imp)){ apply(); assert(C2.nprofiles>0); } }
}
int main(void){ basics(); structure(); combos(); stop_key(); chat(); profiles(); panel(); editing(); shared_and_many(); numerals_and_files(); puts("feature tests passed"); fflush(stdout); fuzz(); puts("all engine tests passed"); return 0; }
