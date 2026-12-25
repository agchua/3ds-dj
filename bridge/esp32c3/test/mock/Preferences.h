#pragma once
extern bool mock_pref;
struct Preferences { bool begin(const char *, bool = false, const char * = nullptr) { return true; } bool getBool(const char *, bool d = false) { return mock_pref || d; } size_t putBool(const char *, bool v) { mock_pref = v; return 1; } };
