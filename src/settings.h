// settings.h - userdata\settings.txt: key = value lines, '#' comments. F5 reloads it in game.
#pragma once
#include <string>

namespace settings {

void SetDefaultText(const char* text); // before Load: another program's defaults (default: Tempest 2000's)
void Load(const std::string& path);   // missing file: written with the defaults
bool Reload();                          // true if the file changed
double Num(const std::string& key, double def);
std::string Str(const std::string& key, const std::string& def);
// The value a fresh settings file has for key (the program's default text), else def.
std::string Default(const std::string& key, const std::string& def);
void Set(const std::string& key, const std::string& value);  // in memory only (--set= on the command line)
void Save(const std::string& key, const std::string& value); // in memory and written to the file (comments kept)
// Changes with every Load / Reload / Set / Save: a value kept from before a change must be read again.
unsigned Generation();
// Num for values read every picture (the main thread only): kept by key (the literal's address) and default, and
// looked up again only after a change. A bonus round made ~4,600 lookups a second (2026-12-16).
double NumOften(const char* key, double def);

}  // namespace settings
