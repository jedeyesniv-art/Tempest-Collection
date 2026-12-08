// t2k_menu.cpp - see t2k_menu.h.
#include "t2k_menu.h"
#include "crt_menu.h"

#include "controls.h"

#include "pads.h"
#include "settings.h"

namespace t2k_menu {

void Install(bool from_launcher) {
  // Owner's defaults: A fire, B / RB Superzapper, X / LT / RT jump, Y Option, LB camera, Start pause.
  //                                  a      b     x      y        lb       rb    lt     rt     start   ls     rs
  const int defaults[controls::kButtonCount] = {kFire, kZap, kJump, kOption, kCamera, kZap, kJump, kJump, kPause, kNone, kNone};
  controls::Setup({{"fire", "Fire"}, {"jump", "Jump"}, {"zap", "Superzapper"}, {"option", "Option"},
                   {"pause", "Pause"}, {"camera", "Camera view"}},
                  defaults);
  // Keys: as the fixed keyboard was before they could be bound (Z fire, X jump, C Superzapper, O Option, P / Enter
  // Pause); V camera is new.
  controls::SetupKeys({"Z", "X", "C", "O", "P, Return", "V"});

  auto aim = [] { return settings::Str("stick_mode", "lr") == "aim"; };
  auto lr = [] { return settings::Str("stick_mode","lr")=="lr"; };
  auto direct = [] { return settings::Str("stick_mode","lr")=="direct"; };

  menu::SetAccent(1.f, 200 / 255.f, 40 / 255.f);   // the launcher's colour for this game (launcher_view.cpp kStyles)
  menu::Page p;
  p.Button("Resume", menu::kClose, true);
  p.Header("GAME");
  p.Choice("Volume", "volume", {"0", "0.25", "0.5", "0.75", "1", "1.25", "1.5"},
           {"Off", "25%", "50%", "75%", "100%", "125%", "150%"})->def_value = "1";
  p.Button("Return to title", menu::kReturnToTitle, true);
  // Save states (collection, 2026-12-08: userdata\states\t2kn_slotN.state). Both close the menu: the game saves /
  // loads at its next foreground step (the menu opens in the middle of one), at most a frame or two later.
  p.Choice("Save slot", "state_slot", {"1", "2", "3", "4", "5"}, {"1", "2", "3", "4", "5"});
  p.Button("  Save state", menu::kSaveState, true)->slot_info = true;
  p.Button("  Load state", menu::kLoadState, true)->slot_info = true;
  p.Choice("Camera view", "camera_view", {"0", "1", "2"}, {"Standard", "Whole web", "Close-up"});
  p.Header("CONTROLS");
  p.Choice("Controller", "controller", {"auto"}, {"Any (last used)"})->refresh = pads::FillChoice;
  p.Choice("Stick mode", "stick_mode", {"lr", "direct", "aim"}, {"Left / right", "Direct analog", "Aim (point at lane)"});
  p.Sub("Fine-tune stick");
  p.Number("Top speed", "lr_max_speed", 0.20, 0.80, 0.01, "%.2f", 0.20)->when = lr;
  p.Number("Ramp to top speed (frames)", "lr_ramp_frames", 1, 40, 1, "%.0f", 1)->when = lr;
  p.Number("First-frame speed", "lr_ramp_start", 0, 1, 0.05, "%.2f", 0)->when = lr;
  p.Number("Deflection curve", "lr_curve", 1, 3, 0.1, "%.1f", 1)->when = lr;
  p.Number("Deadzone", "lr_deadzone", 0.05, 0.5, 0.01, "%.2f", 0.05)->when = lr;
  p.Number("Ease-off (frames)", "lr_release_frames", 0, 8, 1, "%.0f", 0)->when = lr;
  p.Number("Deflection curve", "direct_curve", 1, 3, 0.1, "%.1f", 1)->when = direct;
  p.Number("Deadzone", "direct_deadzone", 0.05, 0.5, 0.01, "%.2f", 0.05)->when = direct;
  p.Number("Top speed", "aim_max_speed", 0.2, 1.2, 0.05, "%.2f", 0.2)->when = aim;
  p.Number("Closing speed", "aim_gain", 0.1, 1.0, 0.05, "%.2f", 0.1)->when = aim;
  p.Number("Push needed to aim", "aim_threshold", 0.3, 0.9, 0.05, "%.2f", 0.3)->when = aim;
  p.Sub("");
  // A USB spinner / trackball / mouse (or a Deck trackpad as mouse) turns the claw, with the pad (t2k.cpp g_mouse).
  // Mouse buttons: left fire, right jump, middle Superzapper.
  p.Number("Spinner / mouse (0 = off)", "t2k_mouse", 0, 5, 0.05, "%.2fx", 1);
  auto mouse_on = [] { return settings::Num("t2k_mouse", 1) > 0; };
  p.Choice("  Spinner direction", "t2k_mouse_reverse", {"0", "1"}, {"Normal", "Reversed"})->when = mouse_on;
  p.Binds();
  p.Header("AUDIO");
  p.Choice("3D sound", "t2k_spatial_audio", {"1","0"}, {"On","Off"});
  p.Choice("Two-effect limit", "t2k_two_effects", {"0","1"}, {"Off","On"});
  p.Header("PICTURE");
  // Graphics: Frogacuda's Enhanced, the Jaguar's Original, or our Remaster (the emulated t2k.exe's renderer)
  p.Choice("Graphics", "t2k_enhanced", {"1","0","2"}, {"Enhanced","Original","Remaster"});
  p.Choice("Frame cap", "t2k_frame_cap", {"0","30","60","120"}, {"Native refresh","30","60","120"});
  auto enhanced = [] { return settings::Num("t2k_enhanced",1)==1; };
  auto rem = [] { return settings::Num("t2k_enhanced",1)==2; };
  // (the bridge's own: hidden setting t2k_remaster_engine = 0; the new engine draws 120 Hz pictures, his melts,
  // and pixel art sharp at the pages' resolution)
  auto bridge = [] { return settings::Num("t2k_enhanced",1)==2 && settings::Num("t2k_remaster_engine",1)==0; };
  p.Choice("  Smooth motion", "remaster_interpolate", {"1", "0"}, {"On", "Off"})->when = bridge;
  p.Choice("  Native screen effects (melts, title, menus)", "remaster_feedback", {"1", "0"}, {"On", "Off"})->when = bridge;
  p.Choice("  Pixel art (text, HUD, menus)", "picture_filter", {"sharp", "smooth"},
           {"Sharp pixels", "Soft (bilinear)"})->when = bridge;
  p.Sub("Fine-tune remaster");
  p.Number("Particle size (x original)", "remaster_particle_size", 0.5, 3.0, 0.1, "%.1f", 1.4)->when = rem;
  p.Number("Enemy spawn dots (x size)", "remaster_spawn_size", 0.5, 3.0, 0.1, "%.1f", 2.5)->when = rem;
  p.Number("Lightning width (0 = original)", "remaster_bolt_width", 0.0, 5.0, 0.25, "%.2f", 2.0)->when = rem;
  p.Choice("Lightning glow", "remaster_bolt_glow", {"1", "0"}, {"On", "Off"})->when = rem;
  p.Number("Enemy bullet glow (0 = off)", "remaster_shot_glow", 0.0, 3.0, 0.1, "%.1f", 0.5)->when = rem;
  p.Number("Enemy bullet size (0 = exact)", "remaster_shot_size", 0.0, 2.0, 0.1, "%.1f", 0.5)->when = rem;
  p.Number("Power-up min brightness (0 = original)", "remaster_pup_floor", 0.0, 1.0, 0.05, "%.2f", 0.7)->when = rem;
  p.Number("Power-up glow (0 = off)", "remaster_pup_glow", 0.0, 3.0, 0.1, "%.1f", 1.0)->when = rem;
  p.Sub("");
  p.Choice("Solid models", "t2k_solid_models", {"1", "0"}, {"Antialiased triangles", "Original pixels"})->when = enhanced;
  p.Choice("Wireframes and webs", "t2k_vector_web", {"1", "0"}, {"Vector beams", "Original pixels"})->when = enhanced;
  p.Choice("Stars and particles", "t2k_photon_stars", {"1", "0"}, {"Glowing photons", "Original pixels"})->when = enhanced;
  p.Choice("Title and Melt-O-Vision", "t2k_bicubic_feedback", {"1", "0"}, {"Smooth bicubic", "Original steps"})->when = enhanced;
  p.Button("Fullscreen", menu::kToggleFullscreen);
  // The CRT (owner, 2026-12-08): Remaster's (CRT++ by default) and Original's (its own look setting, off by
  // default; the sliders shared); his Enhanced is shown plain
  const auto only = [&p](size_t from, int graphics) {
    for (size_t i = from; i < p.items.size(); ++i) {
      auto& item = p.items[i];
      if (item.when)
        item.when = [shown = item.when, graphics] { return settings::Num("t2k_enhanced", 1) == graphics && shown(); };
      else
        item.when = [graphics] { return settings::Num("t2k_enhanced", 1) == graphics; };
    }
  };
  const size_t original_from = p.items.size();
  crt_menu::Add(p, 2, 0, "t2k_original_crt");
  only(original_from, 0);
  const size_t crt_from = p.items.size();
  crt_menu::Add(p, 2, 2);   // as t2k.exe (CRT++ by default)
  // layers (step 3): the CRT++ trails grow from the light layer alone (vectors, stars, particles, glows)
  p.Choice("  CRT++ trails from", "t2k_trail_layers", {"1", "0"}, {"Lights (vectors, particles)", "Whole picture"})->when =
      [] { return settings::Num("crt", 2) == 2; };
  only(crt_from, 2);
  p.Header("");
  p.ResetAll();
  p.Button(from_launcher ? "Return to launcher" : "Quit", menu::kQuit, true);
  menu::SetPage("TEMPEST 2000 - SETTINGS", std::move(p));
}

}  // namespace t2k_menu
