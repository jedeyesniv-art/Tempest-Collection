// flipper.cpp - Tempest 2000's Flipper (yak.s run_flipper, $80AE56) and everything it calls, ported to C++ line for
// line: its three modes (rail = climbing, flipto = flipping to a lane, stopped), the flip decisions (flip_set /
// _fset / flip_set_left / right), catching the player (clan / gotu / h2h), firing (alienfire), dying (fkillme:
// doscore, do_oneup, killme) and the object list (insertobject / MoveLink). collie / zappit / rannum: collie.cpp.
// The sound driver call (fox -> PLAYFX2) goes through External (t2k_native.h).
// Checked against the emulator by the oracle (oracle.cpp, t2k.exe --oracle=run_flipper).
//
// Conventions as collie.cpp: each 68K line is in the comment beside its C++; "bra x" = return x(c, m); word / byte
// moves into data registers keep the upper bits (Cpu::setw / setb); c.z = the Z flag where a caller branches on it.
#include "t2k_native.h"
#include "t2k_symbols.h"

namespace t2knative {
using namespace t2ksym;
namespace {

using W = int16_t;
inline W sw(uint32_t r) { return Cpu::sw(r); }
inline W mw(Mem& m, uint32_t a) { return W(m.r16(a)); }

void fkillme(Cpu& c, Mem& m);
void killme(Cpu& c, Mem& m);
void flip_set(Cpu& c, Mem& m);
void flip_set_left(Cpu& c, Mem& m);
void flip_set_right(Cpu& c, Mem& m);
void zzzz(Cpu& c, Mem& m);
void stdrail(Cpu& c, Mem& m);
void stdstop(Cpu& c, Mem& m);
void gotu(Cpu& c, Mem& m);
void insertobject(Cpu& c, Mem& m);

// jmp (aN) through the game's tables: the routines this tree can reach. Anything else: not ported.
void Jump(uint32_t a, Cpu& c, Mem& m);

// ---- sound -------------------------------------------------------------------------------------------------
// fox ($810EAE): play the sound effect in sfx (priority sfx_pri, volume sfx_vol, pitch sfx_pitch) through the
// driver's PLAYFX2; its handle goes to handl. d0-d3 / a0 are saved and restored.
void fox(Cpu& c, Mem& m) {
  Cover("fox");
  const Cpu s = c;                                      // movem.l d0-d3/a0,-(a7)
  Cpu::setw(c.d[0], m.r16(sfx));                        // move sfx,d0
  Cpu::setw(c.d[0], c.d[0] << 3);                       // lsl #3,d0
  Cpu::setw(c.d[1], c.d[0]);                            // move d0,d1
  Cpu::setw(c.d[0], c.d[0] << 2);                       // lsl #2,d0
  Cpu::setw(c.d[0], c.d[0] + c.d[1]);                   // add d1,d0      (x40: samtab entries)
  c.a[0] = samtab;                                      // lea samtab,a0
  c.a[0] = c.a[0] + 20 + sw(c.d[0]);                    // lea 20(a0,d0.w),a0
  Cpu::setw(c.d[1], m.r16(sfx_pri));                    // move sfx_pri,d1
  Cpu::setw(c.d[2], m.r16(sfx_vol));                    // move sfx_vol,d2
  c.d[3] = m.r32(sfx_pitch);                            // move.l sfx_pitch,d3
  External(PLAYFX2, c, m);                              // jsr PLAYFX2
  if (m.unsupported) return;
  m.w16(handl, uint16_t(c.d[0]));                       // move d0,handl
  m.w16(sfx_pri, 0);                                    // clr sfx_pri
  m.w16(sfx_vol, 0);                                    // clr sfx_vol
  m.w32(sfx_pitch, 0);                                  // clr.l sfx_pitch
  for (int i = 0; i < 4; ++i) c.d[i] = s.d[i];          // movem.l (a7)+,d0-d3/a0
  c.a[0] = s.a[0];
}

// ---- the object list -----------------------------------------------------------------------------------------
// MoveLink ($8138xx): unlink a0 (prev a1, next a2) from the list headed at (a4) and put it at the top of (a3).
void MoveLink(Cpu& c, Mem& m) {
  Cover("MoveLink");
  if (c.a[1] == 0xFFFFFFFFu) {                          // cmpa.l #-1,a1 / bne ML1
    m.w32(c.a[4], c.a[2]);                              // move.l a2,(a4)
    if (c.a[1] == c.a[2]) goto NewLink;                 // cmpa.l a1,a2 / beq NewLink
  }
  if (c.a[2] == 0xFFFFFFFFu) {                          // ML1: cmpa.l #-1,a2 / bne ML2
    m.w32(c.a[1] + 60, c.a[2]);                         // move.l a2,60(a1)
    goto NewLink;                                       // bra NewLink
  }
  if (c.a[1] != 0xFFFFFFFFu) m.w32(c.a[1] + 60, c.a[2]);   // ML2: cmpa.l #-1,a1 / beq ml3 / move.l a2,60(a1)
  m.w32(c.a[2] + 56, c.a[1]);                           // ml3: move.l a1,56(a2)
NewLink:
  c.a[4] = m.r32(c.a[3]);                               // NewLink: move.l (a3),a4
  if (c.a[4] == 0xFFFFFFFFu) {                          // cmpa.l #-1,a4 / bne NL1
    m.w32(c.a[3], c.a[0]);                              // move.l a0,(a3)
    m.w32(c.a[0] + 56, 0xFFFFFFFFu);                    // move.l #-1,56(a0)
    m.w32(c.a[0] + 60, 0xFFFFFFFFu);                    // move.l #-1,60(a0)
  } else {
    m.w32(c.a[0] + 56, 0xFFFFFFFFu);                    // NL1: move.l #-1,56(a0)
    m.w32(c.a[4] + 56, c.a[0]);                         // move.l a0,56(a4)
    m.w32(c.a[0] + 60, c.a[4]);                         // move.l a4,60(a0)
    m.w32(c.a[3], c.a[0]);                              // move.l a0,(a3)
  }
  Cpu::setw(c.d[0], 0);                                 // clr d0
  c.z = true;
}

// insertobject: the free object in a0 joins activeobjects.
void insertobject(Cpu& c, Mem& m) {
  Cover("insertobject");
  m.w16(c.a[0] + 50, 0);                                // clr 50(a0)
  c.a[1] = m.r32(c.a[0] + 56);                          // move.l 56(a0),a1
  c.a[2] = m.r32(c.a[0] + 60);                          // move.l 60(a0),a2
  m.w16(ofree, uint16_t(m.r16(ofree) - 1));             // sub #1,ofree
  c.a[3] = activeobjects;                               // lea activeobjects,a3
  c.a[4] = freeobjects;                                 // lea freeobjects,a4
  MoveLink(c, m);                                       // bra MoveLink
}

// ---- messages, the web ---------------------------------------------------------------------------------------
void setmsg(Cpu& c, Mem& m) {
  Cover("setmsg");
  m.w16(msgtim1, 100);                                  // move #100,msgtim1
  m.w16(msgtim2, 50);                                   // move #50,msgtim2
  m.w32(msgxv, c.d[0]);                                 // move.l d0,msgxv
  m.w32(msgyv, c.d[1]);                                 // move.l d1,msgyv
  m.w32(msgxs, 0x10000);                                // move.l #$10000,msgxs
  m.w32(msgys, 0x10000);                                // move.l #$10000,msgys
  m.w32(msg, c.a[0]);                                   // move.l a0,msg
}

// webinfo: the lane 16(a6)'s side vertices (d0,d1) / (d2,d3) and midpoint (d4,d5); a1 = past the lane's entry.
void webinfo(Cpu& c, Mem& m) {
  Cover("webinfo");
  Cpu::setw(c.d[0], m.r16(c.a[6] + 16));                // move 16(a6),d0
  c.a[1] = m.r32(web_ptab);                             // webi: move.l web_ptab,a1
  Cpu::setw(c.d[0], c.d[0] << 2);                       // asl #2,d0
  c.a[1] = c.a[1] + sw(c.d[0]);                         // lea 0(a1,d0.w),a1
  Cpu::setw(c.d[0], m.r16(c.a[1])), c.a[1] += 2;        // move (a1)+,d0
  Cpu::setw(c.d[1], m.r16(c.a[1])), c.a[1] += 2;        // move (a1)+,d1
  Cpu::setw(c.d[2], m.r16(c.a[1])), c.a[1] += 2;        // move (a1)+,d2
  Cpu::setw(c.d[3], m.r16(c.a[1])), c.a[1] += 2;        // move (a1)+,d3
  Cpu::setw(c.d[0], c.d[0] - m.r16(web_x));             // sub web_x,d0
  Cpu::setw(c.d[2], c.d[2] - m.r16(web_x));             // sub web_x,d2
  Cpu::setw(c.d[1], c.d[1] - 8);                        // sub #8,d1
  Cpu::setw(c.d[3], c.d[3] - 8);                        // sub #8,d3
  for (int r : {0, 1, 2, 3}) Cpu::setw(c.d[r], c.d[r] << 2);   // asl #2,d0 .. d3
  Cpu::setw(c.d[4], c.d[2]);                            // move d2,d4
  Cpu::setw(c.d[5], c.d[3]);                            // move d3,d5
  Cpu::setw(c.d[4], c.d[4] - c.d[0]);                   // sub d0,d4
  Cpu::setw(c.d[5], c.d[5] - c.d[1]);                   // sub d1,d5
  Cpu::setw(c.d[4], uint16_t(sw(c.d[4]) >> 1));         // asr #1,d4
  Cpu::setw(c.d[5], uint16_t(sw(c.d[5]) >> 1));         // asr #1,d5
  Cpu::setw(c.d[4], c.d[4] + c.d[0]);                   // add d0,d4
  Cpu::setw(c.d[5], c.d[5] + c.d[1]);                   // add d1,d5
}

// toweb: fix the object on its lane's midpoint, facing the lane's orientation.
void toweb(Cpu& c, Mem& m) {
  Cover("toweb");
  webinfo(c, m);                                        // bsr webinfo
  c.d[4] = c.d[4] << 16;                                // swap d4 / clr d4
  c.d[5] = c.d[5] << 16;                                // swap d5 / clr d5
  m.w32(c.a[6] + 4, c.d[4]);                            // move.l d4,4(a6)
  m.w32(c.a[6] + 8, c.d[5]);                            // move.l d5,8(a6)
  Cpu::setw(c.d[6], m.r16(c.a[6] + 16));                // move 16(a6),d6
  Cpu::setw(c.d[6], c.d[6] << 1);                       // lsl #1,d6
  c.a[1] = m.r32(web_otab);                             // move.l web_otab,a1
  m.w16(c.a[6] + 28, m.r16(c.a[1] + sw(c.d[6])));       // move 0(a1,d6.w),28(a6)
}

void topulsar(Cpu& c, Mem& m) {
  Cover("topulsar");
  m.w16(c.a[6] + 34, 1);                                // move #1,34(a6)    draw_vex: draw
  m.w16(c.a[6] + 38, 0);                                // clr 38(a6)
  m.w16(c.a[6] + 54, 11);                               // move #11,54(a6)   run_vex: run_pulsar
  toweb(c, m);                                          // bra toweb
}

// ---- dying and scoring ---------------------------------------------------------------------------------------
// kime: stop moving, draw the explosion (changex).
void kime(Cpu& c, Mem& m) {
  m.w16(c.a[6] + 54, 0);                                // move #0,54(a6)
  m.w16(c.a[6] + 34, 9);                                // move #9,34(a6)
}

void sphkillme(Cpu& c, Mem& m) {
  Cover("sphkillme");
  m.w16(c.a[6] + 48, 1);                                // move #1,48(a6)
  rannum(c, m);                                         // ospher: bsr rannum
  Cpu::setw(c.d[0], c.d[0] & 0xF);                      // and #$f,d0
  Cpu::setw(c.d[0], c.d[0] << 4);                       // lsl #4,d0
  m.w16(c.a[6] + 46, uint16_t(c.d[0]));                 // move d0,46(a6)
  kime(c, m);                                           // bra kime
}

void killme(Cpu& c, Mem& m) {
  Cover("killme");
  Cpu::setw(c.d[0], 0x10);                              // move #$10,d0   'Normal Explosion'
  m.w16(sfx, uint16_t(c.d[0]));                         // move d0,sfx
  m.w16(sfx_pri, 2);                                    // move #2,sfx_pri
  rannum(c, m);                                         // bsr rannum
  c.d[0] &= 0xFF;                                       // and.l #$ff,d0
  c.d[0] += 128;                                        // add.l #128,d0
  m.w32(sfx_pitch, c.d[0]);                             // move.l d0,sfx_pitch
  fox(c, m);                                            // jsr fox
  if (m.unsupported) return;
  sphkillme(c, m);                                      // bra sphkillme
}

void do_oneup(Cpu& c, Mem& m) {
  Cover("do_oneup");
  m.w16(lives, uint16_t(m.r16(lives) + 1));             // add #1,lives
  m.w16(lastlives, uint16_t(m.r16(lastlives) + 1));     // add #1,lastlives
  m.w16(sfx, 24);                                       // move #24,sfx
  m.w16(sfx_pri, 3);                                    // move #3,sfx_pri
  fox(c, m);                                            // jsr fox
  if (m.unsupported) return;
  if (m.r16(noxtra) != 0) return;                       // tst noxtra / bne rrts
  m.w16(holiday, 50);                                   // move #50,holiday
  m.w16(ud_score, 1);                                   // move #1,ud_score
  if (mw(m, ofree) < 0) return;                         // tst ofree / bmi rrts
  c.a[0] = m.r32(freeobjects);                          // move.l freeobjects,a0
  c.d[0] = m.r32(vp_xtarg);                             // move.l vp_xtarg,d0
  c.d[1] = m.r32(vp_ytarg);                             // move.l vp_ytarg,d1
  c.d[0] = uint32_t(int32_t(c.d[0]) >> 5);              // asr.l #5,d0
  c.d[1] = uint32_t(int32_t(c.d[1]) >> 5);              // asr.l #5,d1
  m.w32(c.a[0] + 4, 0);                                 // clr.l 4(a0)
  m.w32(c.a[0] + 8, 0);                                 // clr.l 8(a0)
  m.w16(c.a[0] + 12, webz + 100);                       // move #webz+100,12(a0)
  m.w32(c.a[0] + 20, c.d[0]);                           // move.l d0,20(a0)
  m.w32(c.a[0] + 24, c.d[1]);                           // move.l d1,24(a0)
  m.w32(c.a[0], m.r32(_oneup));                         // move.l _oneup,(a0)
  m.w16(c.a[0] + 36, 0);                                // clr 36(a0)
  m.w16(c.a[0] + 38, 30);                               // move #30,38(a0)
  m.w16(c.a[0] + 42, 0xFFFF);                           // move #-1,42(a0)
  m.w16(c.a[0] + 44, 4);                                // move #4,44(a0)
  m.w16(c.a[0] + 34, 2);                                // move #2,34(a0)
  m.w16(c.a[0] + 28, 0);                                // clr 28(a0)
  m.w16(c.a[0] + 54, 12);                               // move #12,54(a0)   run_vex: oblow
  m.w16(c.a[0] + 52, 0);                                // clr 52(a0)
  m.w16(c.a[0] + 46, 150);                              // move #150,46(a0)
  if (m.r16(blanka) != 0) m.w16(c.a[0] + 34, 7);        // tst blanka / beq veconeup / move #7,34(a0)
  insertobject(c, m);                                   // veconeup: bsr insertobject
}

// doscore: add the score for object type d0 (scores table: digit, count); a one-up every 20,000.
void doscore(Cpu& c, Mem& m) {
  Cover("doscore");
  if (m.r16(h2h) != 0) return;                          // tst h2h / bne rrts
  c.a[0] = m.r32(score);                                // move.l score,a0
  c.a[1] = scores;                                      // lea scores,a1
  Cpu::setw(c.d[0], c.d[0] << 1);                       // asl #1,d0
  Cpu::setw(c.d[1], 0);                                 // clr d1
  Cpu::setb(c.d[1], m.r8(c.a[1] + sw(c.d[0]) + 1));     // move.b 1(a1,d0.w),d1
  Cpu::setb(c.d[0], m.r8(c.a[1] + sw(c.d[0])));         // move.b 0(a1,d0.w),d0
  if (m.r16(beastly) != 0) {                            // scorer: tst beastly / beq ndbl
    if (uint16_t(c.d[1]) == 0) Cpu::setw(c.d[1], 1);    // tst d1 / bne shftit / move #1,d1
    else Cpu::setw(c.d[1], c.d[1] << 1);                // shftit: lsl #1,d1
  }
  for (;;) {
    Cpu::setw(c.d[2], c.d[0]);                          // ndbl: move d0,d2
    for (;;) {
      c.a[2] = c.a[0] + sw(c.d[0]);                     // adddig: lea 0(a0,d0.w),a2
      m.w8(c.a[2], uint8_t(m.r8(c.a[2]) + 1));          // add.b #1,(a2)
      if (int8_t(m.r8(c.a[2])) < 10) break;             // cmp.b #10,(a2) / blt nnxtdig
      m.w8(c.a[2], 0);                                  // clr.b (a2)
      Cpu::setw(c.d[0], c.d[0] - 1);                    // sub #1,d0
      if (sw(c.d[0]) < 0) break;                        // bmi nnxtdig
      if (uint16_t(c.d[0]) != 3) continue;              // cmp #3,d0 / bne adddig
      if ((m.r8(c.a[0] + sw(c.d[0])) & 1) == 0) continue;   // btst.b #0,0(a0,d0.w) / beq adddig
      const Cpu s = c;                                  // movem.l d0-d2/a0-a2,-(a7)
      do_oneup(c, m);                                   // bsr do_oneup
      if (m.unsupported) return;
      for (int i = 0; i < 3; ++i) c.d[i] = s.d[i], c.a[i] = s.a[i];   // movem.l (a7)+,d0-d2/a0-a2
    }                                                   // bra adddig
    Cpu::setw(c.d[0], c.d[2]);                          // nnxtdig: move d2,d0
    Cpu::setw(c.d[1], c.d[1] - 1);                      // dbra d1,ndbl
    if (uint16_t(c.d[1]) == 0xFFFF) break;
  }
  m.w16(ud_score, 1);                                   // move #1,ud_score
}

// fkillme: score a Flipper (type 0) and start it exploding.
void fkillme(Cpu& c, Mem& m) {
  Cover("fkillme");
  Cpu::setw(c.d[0], 0);                                 // clr d0
  doscore(c, m);                                        // fkm: bsr doscore
  if (m.unsupported) return;
  killme(c, m);                                         // bra killme
}

// ---- firing --------------------------------------------------------------------------------------------------
void alienfire(Cpu& c, Mem& m) {
  Cover("alienfire");
  m.w8(a_firerate, uint8_t(m.r8(a_firerate) - 1));      // sub.b #1,a_firerate
  if (int8_t(m.r8(a_firerate)) >= 0) return;            // bpl rrts
  m.w8(a_firerate, m.r8(a_firerate + 1));               // move.b a_firerate+1,a_firerate
  if (mw(m, wave_tim) == -2) return;                    // afid: cmp #-2,wave_tim / beq rrts
  if (mw(m, ashots) < 0) return;                        // tst ashots / bmi rrts
  if (mw(m, c.a[6] + 12) <= W(webz - 20)) return;       // cmp #webz-20,12(a6) / ble rrts
  Cover("alienfire: fires");
  c.a[0] = m.r32(freeobjects);                          // move.l freeobjects,a0
  m.w16(ashots, uint16_t(m.r16(ashots) - 1));           // sub #1,ashots
  m.w16(afree, uint16_t(m.r16(afree) - 1));             // sub #1,afree
  c.d[0] = m.r32(_shot);                                // move.l _shot,d0
  m.w16(c.a[0] + 20, 0);                                // clr 20(a0)
  if (m.r16(blanka) != 0) c.d[0] = uint32_t(-3);        // tst blanka / beq vfyre / move.l #-3,d0   (s_shot)
  m.w32(c.a[0], c.d[0]);                                // vfyre: move.l d0,(a0)
  for (uint32_t o : {4u, 8u, 12u, 16u}) m.w32(c.a[0] + o, m.r32(c.a[6] + o));   // move.l 4(a6),4(a0) .. 16
  m.w32(c.a[0] + 28, 0);                                // clr.l 28(a0)
  m.w16(c.a[0] + 32, 0);                                // clr 32(a0)
  m.w16(c.a[0] + 34, 1);                                // move #1,34(a0)
  m.w16(c.a[0] + 40, 0x48);                             // move #$48,40(a0)
  m.w16(c.a[0] + 42, 0);                                // move #0,42(a0)
  m.w16(c.a[0] + 44, 0);                                // clr 44(a0)
  m.w16(c.a[0] + 52, 1);                                // move #1,52(a0)
  m.w16(c.a[0] + 54, 8);                                // move #8,54(a0)   run_vex: run_ashot
  insertobject(c, m);                                   // bra insertobject
}

// ---- catching the player -------------------------------------------------------------------------------------
// clan: is a vulnerable claw (list from a0, d1 players) in lane d0 and within 2 of our Z? Z set + d2 = 0 if so.
void clan(Cpu& c, Mem& m) {
  Cover("clan");
  for (;;) {
    if (m.r16(c.a[0] + 52) != 0 && m.r16(c.a[0] + 16) == uint16_t(c.d[0])) {   // tst 52(a0) / beq clnxt / cmp 16(a0),d0 / beq clan2
      Cpu::setw(c.d[2], m.r16(c.a[6] + 12));            // clan2: move 12(a6),d2
      Cpu::setw(c.d[2], c.d[2] - m.r16(c.a[0] + 12));   // sub 12(a0),d2
      if (sw(c.d[2]) < 0) Cpu::setw(c.d[2], 0u - c.d[2]);   // bpl rokki / neg d2
      if (sw(c.d[2]) <= 2) {                            // rokki: cmp #2,d2 / bgt clnxt
        Cpu::setw(c.d[2], 0);                           // clr d2
        c.z = true;
        return;
      }
    }
    Cpu::setw(c.d[1], c.d[1] - 1);                      // clnxt: sub #1,d1
    if (uint16_t(c.d[1]) == 0) break;                   // beq snee
    c.a[0] = m.r32(c.a[0] + 56);                        // move.l 56(a0),a0
  }                                                     // bra clan
  Cpu::setw(c.d[0], 1);                                 // snee: move #1,d0
  c.z = false;
}

// h2hclan: head to head - the claw we face (claw 2 once past webz) in lane d0? Z set if so.
void h2hclan(Cpu& c, Mem& m) {
  Cover("h2hclan");
  c.a[0] = m.r32(_claw);                                // move.l _claw,a0
  if (mw(m, c.a[6] + 12) >= W(webz)) c.a[0] = m.r32(c.a[0] + 56);   // cmp #webz,12(a6) / blt h2hcol1 / move.l 56(a0),a0
  c.z = m.r16(c.a[0] + 16) == uint16_t(c.d[0]);         // h2hcol1: cmp 16(a0),d0
}

void checlane(Cpu& c, Mem& m) {
  Cover("checlane");
  if (m.r16(h2h) != 0) {                                // tst h2h / beq chchc
    Cpu::setw(c.d[0], m.r16(c.a[6] + 16));              // move 16(a6),d0
    return h2hclan(c, m);
  }
  Cpu::setw(c.d[1], m.r16(players));                    // chchc: move players,d1
  c.a[0] = m.r32(_claw);                                // move.l _claw,a0
  Cpu::setw(c.d[0], m.r16(c.a[6] + 16));                // move 16(a6),d0
  clan(c, m);
}

void zson(Cpu& c, Mem& m) {
  Cover("zson");
  m.w16(sfx, 0x0A);                                     // move #$0a,sfx   'Large Explosion'
  m.w16(sfx_pri, 50);                                   // move #50,sfx_pri
  m.w32(sfx_pitch, 200);                                // move.l #200,sfx_pitch
  fox(c, m);                                            // jsr fox
  if (m.unsupported || m.r16(h2h) != 0) return;         // tst h2h / bne rrts
  m.w16(sfx, 0x0A);                                     // move #$0a,sfx
  m.w16(sfx_pri, 50);                                   // move #50,sfx_pri
  m.w32(sfx_pitch, 196);                                // move.l #196,sfx_pitch
  fox(c, m);                                            // jmp fox
}

// h2hckill: head to head - the claw in a4 is caught: explode it, count the round, maybe someone has won.
void h2hckill(Cpu& c, Mem& m) {
  Cover("h2hckill");
  if (mw(m, _won) >= 0) return;                         // tst _won / bpl rrts
  if (m.r16(c.a[4] + 48) != 0) return;                  // tst 48(a4) / bne rrts
  m.w16(c.a[4] + 48, 0xFFFF);                           // move #-1,48(a4)
  zson(c, m);                                           // bsr zson
  if (m.unsupported) return;
  if (c.a[4] != m.r32(_claw)) {                         // cmp.l _claw,a4 / beq bunce_p2
    m.w16(l_sc, uint16_t(m.r16(l_sc) + 1));             // bunce_p1: add #1,l_sc
    m.w16(l_ud, 1);                                     // move #1,l_ud
    if (m.r16(l_sc) != 4) return;                       // cmp #4,l_sc / bne rrts
    m.w8(wonmsg + 7, '1');                              // move.b #'1',wonmsg+7
    m.w16(p1wins, uint16_t(m.r16(p1wins) + 1));         // add #1,p1wins
    c.a[0] = wonmsg;                                    // lea wonmsg,a0
  } else {
    m.w16(r_sc, uint16_t(m.r16(r_sc) + 1));             // bunce_p2: add #1,r_sc
    m.w16(r_ud, 1);                                     // move #1,r_ud
    if (m.r16(r_sc) != 4) return;                       // cmp #4,r_sc / bne rrts
    if (m.r16(practise) != 0) {                         // tst practise / bne p2_prac
      c.a[0] = wonprc;                                  // p2_prac: lea wonprc,a0
    } else {
      m.w8(wonmsg + 7, '2');                            // move.b #'2',wonmsg+7
      m.w16(p2wins, uint16_t(m.r16(p2wins) + 1));       // add #1,p2wins
      c.a[0] = wonmsg;                                  // lea wonmsg,a0
    }
  }
  m.w16(_won, 180);                                     // showwin: move #180,_won
  c.d[0] = 0;                                           // clr.l d0
  c.d[1] = 0x8000;                                      // move.l #$8000,d1
  setmsg(c, m);                                         // bra setmsg
}

void h2hgotu(Cpu& c, Mem& m) {
  c.a[4] = c.a[0];                                      // move.l a0,a4
  h2hckill(c, m);                                       // jsr h2hckill
  if (m.unsupported) return;
  fkillme(c, m);                                        // jmp fkillme
}

// gotu: the Flipper caught the player (a0 = the claw).
void gotu(Cpu& c, Mem& m) {
  Cover("gotu");
  if (mw(m, wave_tim) == -2) return;                    // cmp #-2,wave_tim / beq rrts   (zooming: safe)
  m.w16(sfx, 25);                                       // move #25,sfx   'scream'
  m.w16(sfx_pri, 101);                                  // move #101,sfx_pri
  fox(c, m);                                            // jsr fox
  if (m.unsupported) return;
  m.w16(handl1, m.r16(handl));                          // move handl,handl1
  m.w16(sfx_pri, 101);                                  // move #101,sfx_pri
  fox(c, m);                                            // jsr fox
  if (m.unsupported) return;
  m.w16(handl2, m.r16(handl));                          // move handl,handl2
  if (m.r16(players) == 2 && m.r16(lives) != 0) {       // cmp #2,players / bne singl_snatch / tst lives / beq ..
    m.w16(c.a[0] + 54, 13);                             // move #13,54(a0)   run_vex: go_downc
    m.w16(c.a[0] + 52, 0);                              // clr 52(a0)
    m.w16(c.a[6] + 54, 14);                             // move #14,54(a6)   run_vex: go_downf
    return;
  }
  c.a[0] = gmes1;                                       // singl_snatch: lea gmes1,a0   "Caught You"
  c.d[0] = 0;                                           // clr.l d0
  c.d[1] = 0x8000;                                      // move.l #$8000,d1
  setmsg(c, m);                                         // bsr setmsg
  m.w32(tmtyl, c.a[6]);                                 // move.l a6,tmtyl
  m.w32(routine, take_me_to_your_leader);               // move.l #take_me_to_your_leader,routine
  m.w16(screaming, 1);                                  // move #1,screaming
}

// ---- flipping ------------------------------------------------------------------------------------------------
// zzzz: stop the Flipper; zz: "no flip" (a1 = zzzz, distance 500).
void zz(Cpu& c) {
  c.a[1] = t2ksym::zzzz;
  Cpu::setw(c.d[1], 500);                               // move #500,d1
}
void zzzz(Cpu& c, Mem& m) {
  Cover("zzzz");
  m.w16(c.a[6] + 24, 2);                                // move #2,24(a6)
  m.w16(c.a[6] + 36, 0);                                // move #0,36(a6)
  zz(c);                                                // zz: move.l #zzzz,a1 / move #500,d1
}

// _fset: which way to flip towards the claw a0: a1 = flip_set_left / right (or zzzz), d1 = the distance.
void _fset(Cpu& c, Mem& m) {
  Cover("_fset");
  Cpu::setw(c.d[0], m.r16(c.a[0] + 16));                // move 16(a0),d0
  Cpu::setw(c.d[1], m.r16(c.a[6] + 16));                // move 16(a6),d1
  m.w16(c.a[6] + 38, uint16_t(c.d[1]));                 // move d1,38(a6)
  bool left;
  if (m.r16(connect) == 0) {                            // tst connect / bne seekwrap
    Cpu::setw(c.d[1], c.d[1] - c.d[0]);                 // sub d0,d1
    Cpu::setw(c.d[4], c.d[1]);                          // move d1,d4
    if (sw(c.d[1]) == 0) return zz(c);                  // bgt fsl / blt fsr / bra zz
    left = sw(c.d[1]) > 0;
  } else {
    Cpu::setw(c.d[2], m.r16(web_max));                  // seekwrap: move web_max,d2
    Cpu::setw(c.d[2], uint16_t(sw(c.d[2]) >> 1));       // asr #1,d2
    Cpu::setw(c.d[1], c.d[1] - c.d[0]);                 // sub d0,d1
    Cpu::setw(c.d[4], c.d[1]);                          // move d1,d4
    if (sw(c.d[1]) == 0) return zz(c);                  // bgt lll / blt rrr / bra zz
    if (sw(c.d[1]) > 0) {
      const bool lt = int32_t(sw(c.d[1])) - sw(c.d[2]) < 0;   // lll: sub d2,d1 / blt fsl / bra fsr
      Cpu::setw(c.d[1], c.d[1] - c.d[2]);
      left = lt;
    } else {
      Cpu::setw(c.d[1], 0u - c.d[1]);                   // rrr: neg d1
      const bool lt = int32_t(sw(c.d[1])) - sw(c.d[2]) < 0;   // sub d2,d1 / blt fsr / bra fsl
      Cpu::setw(c.d[1], c.d[1] - c.d[2]);
      left = !lt;
    }
  }
  // fsl: lea flip_set_left,a1 (fsr: right); mode 3 Flippers flip the other way.
  const bool mode3 = m.r16(c.a[6] + 44) == 3;           // cmp #3,44(a6) / bne abs
  c.a[1] = (left != mode3) ? t2ksym::flip_set_left : t2ksym::flip_set_right;
  Cpu::setw(c.d[1], c.d[4]);                            // abs: move d4,d1
  if (sw(c.d[1]) < 0) Cpu::setw(c.d[1], 0u - c.d[1]);   // tst d1 / bpl tart / neg d1
}

// fset / fset4: start the flip to lane 16(a6) (just set): anticlockwise (left: x centre +9, -speed) or clockwise.
void start_flip(Cpu& c, Mem& m, bool anticlockwise) {
  Cpu::setw(c.d[7], m.r16(c.a[6] + 16));                // move 16(a6),d7
  c.a[0] = m.r32(web_otab);                             // move.l web_otab,a0
  Cpu::setw(c.d[7], c.d[7] << 1);                       // asl #1,d7
  Cpu::setw(c.d[6], m.r16(c.a[0] + sw(c.d[7])));        // move 0(a0,d7.w),d6
  Cpu::setw(c.d[6], c.d[6] & 0xFF);                     // and #$ff,d6
  m.w16(c.a[6] + 22, uint16_t(c.d[6]));                 // move d6,22(a6)
  m.w16(c.a[6] + 24, 1);                                // move #1,24(a6)
  m.w16(c.a[6] + 36, anticlockwise ? 9 : uint16_t(-9)); // move #9,36(a6) / move #-9,36(a6)
  Cpu::setw(c.d[7], m.r16(flip_rospeed));               // move flip_rospeed,d7
  if (m.r16(c.a[6] + 44) == 2) Cpu::setw(c.d[7], c.d[7] << 1);   // cmp #2,44(a6) / bne xflip / lsl #1,d7
  if (anticlockwise) Cpu::setw(c.d[7], 0u - c.d[7]);    // xflip: neg d7
  m.w16(c.a[6] + 20, uint16_t(c.d[7]));                 // move d7,20(a6)
  // the lane side the flip pivots on: (d0,d1) for anticlockwise, (d2,d3) for clockwise (from webinfo)
  const int x = anticlockwise ? 0 : 2;
  c.d[x] = c.d[x] << 16;                                // swap / clr
  c.d[x + 1] = c.d[x + 1] << 16;                        // swap / clr
  m.w32(c.a[6] + 4, c.d[x]);                            // move.l d0,4(a6)  (d2)
  m.w32(c.a[6] + 8, c.d[x + 1]);                        // move.l d1,8(a6)  (d3)
}

void flip_set_left(Cpu& c, Mem& m) {
  Cover("flip_set_left");
  if (m.r16(c.a[6] + 16) != 0) {                        // tst 16(a6) / bne fset0
    webinfo(c, m);                                      // fset0: bsr webinfo
    m.w16(c.a[6] + 16, uint16_t(m.r16(c.a[6] + 16) - 1));   // sub #1,16(a6)
    return start_flip(c, m, true);                      // fset
  }
  if (m.r16(connect) == 0) return flip_set_right(c, m); // tst connect / bne fset1 / bra flip_set_right
  Cover("flip_set_left: wrap");
  webinfo(c, m);                                        // fset1: bsr webinfo
  Cpu::setw(c.d[6], m.r16(web_max));                    // move web_max,d6
  Cpu::setw(c.d[6], c.d[6] - 1);                        // sub #1,d6
  m.w16(c.a[6] + 16, uint16_t(c.d[6]));                 // move d6,16(a6)
  start_flip(c, m, true);                               // bra fset
}

void flip_set_right(Cpu& c, Mem& m) {
  Cover("flip_set_right");
  Cpu::setw(c.d[0], m.r16(web_max));                    // move web_max,d0
  Cpu::setw(c.d[0], c.d[0] - 1);                        // sub #1,d0
  if (m.r16(c.a[6] + 16) != uint16_t(c.d[0])) {         // cmp 16(a6),d0 / bne fset2
    webinfo(c, m);                                      // fset2: bsr webinfo
    m.w16(c.a[6] + 16, uint16_t(m.r16(c.a[6] + 16) + 1));   // add #1,16(a6)
    return start_flip(c, m, false);                     // fset4
  }
  if (m.r16(connect) == 0) return flip_set_left(c, m);  // tst connect / bne fset3 / bra flip_set_left
  Cover("flip_set_right: wrap");
  webinfo(c, m);                                        // fset3: bsr webinfo
  m.w16(c.a[6] + 16, 0);                                // clr 16(a6)
  start_flip(c, m, false);                              // bra fset4
}

// flip_set: flip towards the (nearest) player.
void flip_set(Cpu& c, Mem& m) {
  Cover("flip_set");
  if (m.r16(h2h) != 0) {                                // tst h2h / beq ufpset
    c.a[0] = m.r32(_claw);                              // move.l _claw,a0
    if (mw(m, c.a[6] + 12) >= W(webz)) c.a[0] = m.r32(c.a[0] + 56);   // cmp #webz,12(a6) / blt luff / move.l 56(a0),a0
  } else if (m.r16(players) == 2) {                     // ufpset: cmp #2,players / bne uflipset
    Cover("flip_set: 2 players");
    c.a[0] = m.r32(_claw);                              // move.l _claw,a0
    if (m.r16(c.a[0] + 52) != 0) {                      // fsetm: tst 52(a0) / beq fsetnxt
      _fset(c, m);                                      // bsr _fset
      c.a[2] = c.a[1];                                  // move.l a1,a2
      Cpu::setw(c.d[3], c.d[1]);                        // move d1,d3
    } else {
      Cpu::setw(c.d[3], 500);                           // fsetnxt: move #500,d3
      c.a[2] = t2ksym::zzzz;                               // move.l #zzzz,a2
    }
    c.a[0] = m.r32(c.a[0] + 56);                        // _fset2: move.l 56(a0),a0
    if (m.r16(c.a[0] + 52) != 0) {                      // tst 52(a0) / beq fsetfinal
      _fset(c, m);                                      // bsr _fset
    } else {
      Cpu::setw(c.d[1], 500);                           // fsetfinal: move #500,d1
      c.a[1] = t2ksym::zzzz;                               // move.l #zzzz,a1
    }
    if (sw(c.d[1]) < sw(c.d[3])) return Jump(c.a[1], c, m);   // _fset3: cmp d3,d1 / blt toclaw2
    if (sw(c.d[1]) > sw(c.d[3])) return Jump(c.a[2], c, m);   // bgt toclaw1
    if (uint16_t(c.d[1]) == 500) return zzzz(c, m);     // cmp #500,d1 / beq zzzz
    rannum(c, m);                                       // bsr rannum
    if ((c.d[0] & 1) == 0) return Jump(c.a[1], c, m);   // btst #0,d0 / beq toclaw2
    return Jump(c.a[2], c, m);                          // toclaw1: jmp (a2)
  } else {
    c.a[0] = m.r32(_claw);                              // uflipset: move.l _claw,a0
  }
  _fset(c, m);                                          // luff: bsr _fset
  Jump(c.a[1], c, m);                                   // jmp (a1)
}

// ---- the three modes -----------------------------------------------------------------------------------------
void flipimm(Cpu& c, Mem& m) {
  m.w16(c.a[6] + 24, 1);                                // flipimm: move #1,24(a6)
  flip_set(c, m);                                       // bsr flip_set / rts
}

// srail .. : climb by d0 (16.16); at the top of the web, start flipping.
void srail(Cpu& c, Mem& m) {
  m.w32(c.a[6] + 12, m.r32(c.a[6] + 12) - c.d[0]);      // srail: sub.l d0,12(a6)
  if (mw(m, c.a[6] + 12) > W(webz - 80)) return;        // cmp #webz-80,12(a6) / bgt rrts
  m.w16(c.a[6] + 12, webz - 80);                        // move #webz-80,12(a6)
  m.w16(c.a[6] + 14, 0);                                // sra: clr 14(a6)
  flipimm(c, m);
}

void ssar(Cpu& c, Mem& m) {
  alienfire(c, m);                                      // ssar: bsr alienfire
  if (m.unsupported) return;
  c.d[0] = m.r32(flip_zspeed);                          // move.l flip_zspeed,d0
  srail(c, m);
}

void stdrail(Cpu& c, Mem& m) {
  Cover("stdrail");
  collie(c, m);                                         // bsr collie
  if (!c.z) return fkillme(c, m);                       // bne fkillme
  ssar(c, m);
}

void h2hrail(Cpu& c, Mem& m) {
  Cover("h2hrail");
  collie(c, m);                                         // bsr collie
  if (!c.z) return fkillme(c, m);                       // bne fkillme
  c.d[0] = m.r32(flip_zspeed);                          // move.l flip_zspeed,d0
  if (mw(m, c.a[6] + 46) >= 0) return srail(c, m);      // tst 46(a6) / bpl srail
  m.w32(c.a[6] + 12, m.r32(c.a[6] + 12) + c.d[0]);      // add.l d0,12(a6)
  if (mw(m, c.a[6] + 12) < W(webz + 80)) return;        // cmp #webz+80,12(a6) / blt rrts
  m.w16(c.a[6] + 12, webz + 80);                        // move #webz+80,12(a6)
  m.w16(c.a[6] + 14, 0);                                // bra sra: clr 14(a6)
  flipimm(c, m);
}

// beastrail: a Flipper that eats bullets (mcollie: find the bullet without killing it) and turns them round.
void beastrail(Cpu& c, Mem& m) {
  Cover("beastrail");
  Cpu::setw(c.d[6], 1);                                 // mcollie: move #1,d6
  colok1(c, m);                                         //          bra colok1
  if (c.z) return ssar(c, m);                           // beq ssar
  Cpu::setw(c.d[0], m.r16(c.a[6] + 46));                // move 46(a6),d0
  if (uint16_t(c.d[0]) == 0) return fkillme(c, m);      // beq fkillme
  m.w16(c.a[6] + 46, uint16_t(m.r16(c.a[6] + 46) - 1)); // sub #1,46(a6)
  Cpu::setw(c.d[0], c.d[0] + 23);                       // add #23,d0
  c.d[0] &= 0xFF;                                       // and.l #$ff,d0
  c.d[0] = 0u - c.d[0];                                 // neg.l d0
  m.w16(c.a[4] + 34, 1);                                // move #1,34(a4)
  m.w32(c.a[4], c.d[0]);                                // move.l d0,(a4)
  m.w16(c.a[4] + 54, 38);                               // move #38,54(a4)   run_vex: refsht2
  c.a[1] = m.r32(c.a[4] + 24);                          // move.l 24(a4),a1
  m.w32(c.a[1], 0);                                     // clr.l (a1)
}

void rail(Cpu& c, Mem& m) {
  Cover("rail");
  Cpu::setw(c.d[0], m.r16(c.a[6] + 44));                // move 44(a6),d0
  Cpu::setw(c.d[0], c.d[0] << 2);                       // lsl #2,d0
  c.a[0] = railopts;                                    // lea railopts,a0
  c.a[0] = m.r32(c.a[0] + sw(c.d[0]));                  // move.l 0(a0,d0.w),a0
  Jump(c.a[0], c, m);                                   // jmp (a0)
}

// flipto: flipping; when the angle reaches the target lane's, stop on the web.
void flipto(Cpu& c, Mem& m) {
  Cover("flipto");
  if (m.r16(c.a[6] + 44) == 3) {                        // cmp #3,44(a6) / bne flipto1
    c.d[0] = m.r32(flip_zspeed);                        // move.l flip_zspeed,d0
    m.w32(c.a[6] + 12, m.r32(c.a[6] + 12) - c.d[0]);    // sub.l d0,12(a6)
    if (mw(m, c.a[6] + 12) > W(webz - 80)) {            // cmp #webz-80,12(a6) / bgt fspesh0
      m.w8(c.a[6] + 46, uint8_t(m.r8(c.a[6] + 46) - 1));   // fspesh0: sub.b #1,46(a6)
      if (int8_t(m.r8(c.a[6] + 46)) < 0) m.w8(c.a[6] + 46, m.r8(c.a[6] + 47));   // bpl flipto1 / move.b 47(a6),46(a6)
    } else {
      m.w16(c.a[6] + 44, 4);                            // move #4,44(a6)
    }
  }
  Cpu::setw(c.d[0], m.r16(c.a[6] + 20));                // flipto1: move 20(a6),d0
  m.w16(c.a[6] + 28, uint16_t(m.r16(c.a[6] + 28) + c.d[0]));   // add d0,28(a6)
  Cpu::setw(c.d[0], m.r16(c.a[6] + 22));                // move 22(a6),d0
  Cpu::setw(c.d[1], m.r16(c.a[6] + 28));                // flito: move 28(a6),d1
  Cpu::setb(c.d[1], c.d[1] + 128);                      // add.b #128,d1
  Cpu::setw(c.d[1], uint16_t(int8_t(c.d[1])));          // ext d1
  Cpu::setw(c.d[1], c.d[1] & 0xFF);                     // and #$ff,d1
  Cpu::setw(c.d[0], c.d[0] - c.d[1]);                   // sub d1,d0
  if (uint16_t(c.d[0]) == 0) {                          // bne flipcollie
    Cover("flipto: arrived");
    m.w16(c.a[6] + 24, 2);                              // move #2,24(a6)
    m.w16(c.a[6] + 36, 0);                              // move #0,36(a6)
    m.w16(sfx, 28);                                     // move #28,sfx   'tink'
    m.w16(sfx_pri, 2);                                  // move #2,sfx_pri
    fox(c, m);                                          // jsr fox
    if (m.unsupported) return;
    return toweb(c, m);                                 // bra toweb
  }
  Cpu::setw(c.d[0], uint16_t(int8_t(c.d[0])));          // flipcollie: ext d0
  if (sw(c.d[0]) < 0) Cpu::setw(c.d[0], 0u - c.d[0]);   // tst d0 / bpl possie / neg d0
  if (sw(c.d[0]) <= 52) {                               // possie: cmp #52,d0 / bgt flipcolyou
    collie(c, m);                                       // bsr collie
    if (!c.z) return fkillme(c, m);                     // bne fkillme
    return;
  }
  Cpu::setw(c.d[0], m.r16(c.a[6] + 38));                // flipcolyou: move 38(a6),d0
  if (sw(c.d[0]) < 0) return;                           // bmi rrts   (not out of a tanker)
  if (m.r16(h2h) != 0) {                                // tst h2h / beq ucolyou
    h2hclan(c, m);                                      // bsr h2hclan
    if (!c.z) return;                                   // bne rrts
    return h2hgotu(c, m);
  }
  Cpu::setw(c.d[1], m.r16(players));                    // ucolyou: move players,d1
  c.a[0] = m.r32(_claw);                                // move.l _claw,a0
  clan(c, m);                                           // bsr clan
  if (c.z) return gotu(c, m);                           // beq gotu
}

void stdstop(Cpu& c, Mem& m) {
  Cover("stdstop");
  collie(c, m);                                         // bsr collie
  if (!c.z) return fkillme(c, m);                       // bne fkillme
  if (mw(m, c.a[6] + 38) < 0) {                         // tst 38(a6) / bpl stoplgl
    if (mw(m, c.a[6] + 38) == -2) return topulsar(c, m);   // cmp #-2,38(a6) / beq topulsar
    m.w16(c.a[6] + 24, 0);                              // clr 24(a6)
    if (m.r16(c.a[6] + 44) == 3) return flipimm(c, m);  // cmp #3,44(a6) / beq flipimm
    return;
  }
  checlane(c, m);                                       // stoplgl: bsr checlane
  if (c.z) {                                            // bne notgt
    if (m.r16(h2h) == 0) return gotu(c, m);             // tst h2h / beq gotu
    return h2hgotu(c, m);                               // bra h2hgotu
  }
  if (m.r16(beastly) != 0) return flip_set(c, m);       // notgt: tst beastly / bne flip_set
  m.w8(c.a[6] + 26, uint8_t(m.r8(c.a[6] + 26) - 1));    // sub.b #1,26(a6)
  if (int8_t(m.r8(c.a[6] + 26)) >= 0) return;           // bpl rrts
  m.w8(c.a[6] + 26, m.r8(c.a[6] + 27));                 // move.b 27(a6),26(a6)
  flip_set(c, m);                                       // bra flip_set
}

void sustop1(Cpu& c, Mem& m) {
  Cover("sustop1");
  const W t = mw(m, c.a[6] + 48);                       // tst 48(a6)
  if (t == 0) return stdstop(c, m);                     // beq stdstop
  if (t < 0) {                                          // bpl gclock
    m.w16(c.a[6] + 48, uint16_t(t + 1));                // add #1,48(a6)
    flip_set_left(c, m);                                // jsr flip_set_left
    if (m.unsupported || m.r16(c.a[6] + 24) != 2) return;   // cmp #2,24(a6) / bne rrts
    return flip_set_right(c, m);                        // jmp flip_set_right
  }
  m.w16(c.a[6] + 48, uint16_t(t - 1));                  // gclock: sub #1,48(a6)
  flip_set_right(c, m);                                 // jsr flip_set_right
  if (m.unsupported || m.r16(c.a[6] + 24) != 2) return; // cmp #2,24(a6) / bne rrts
  flip_set_left(c, m);                                  // jmp flip_set_left
}

void stopped(Cpu& c, Mem& m) {
  Cover("stopped");
  Cpu::setw(c.d[0], m.r16(c.a[6] + 44));                // move 44(a6),d0
  Cpu::setw(c.d[0], c.d[0] << 2);                       // lsl #2,d0
  c.a[0] = sstopmodes;                                  // lea sstopmodes,a0
  c.a[0] = m.r32(c.a[0] + sw(c.d[0]));                  // move.l 0(a0,d0.w),a0
  Jump(c.a[0], c, m);                                   // jmp (a0)
}

void Jump(uint32_t a, Cpu& c, Mem& m) {
  switch (a & 0xFFFFFF) {
    case t2ksym::rail: return rail(c, m);
    case t2ksym::flipto: return flipto(c, m);
    case t2ksym::stopped: return stopped(c, m);
    case t2ksym::stdrail: return stdrail(c, m);
    case t2ksym::h2hrail: return h2hrail(c, m);
    case t2ksym::beastrail: return beastrail(c, m);
    case t2ksym::stdstop: return stdstop(c, m);
    case t2ksym::sustop1: return sustop1(c, m);
    case t2ksym::zzzz: return zzzz(c, m);
    case t2ksym::flip_set_left: return flip_set_left(c, m);
    case t2ksym::flip_set_right: return flip_set_right(c, m);
    default: m.Unsupported(a);   // a table entry this port doesn't cover
  }
}

}  // namespace

// run_flipper: Superzapper first, else the Flipper's mode (24(a6): 0 rail, 1 flipto, 2 stopped).
void run_flipper(Cpu& c, Mem& m) {
  Cover("run_flipper");
  const W sz = mw(m, _sz);                              // tst _sz / beq flipok / bmi flipok
  if (sz > 0) {
    zappit(c, m);                                       // bsr zappit
    return fkillme(c, m);                               // bra fkillme
  }
  c.a[0] = flipmodes;                                   // flipok: lea flipmodes,a0
  Cpu::setw(c.d[0], m.r16(c.a[6] + 24));                // move 24(a6),d0
  Cpu::setw(c.d[0], c.d[0] << 2);                       // asl #2,d0
  c.a[0] = m.r32(c.a[0] + sw(c.d[0]));                  // move.l 0(a0,d0.w),a0
  Jump(c.a[0], c, m);                                   // jmp (a0)
}

}  // namespace t2knative
