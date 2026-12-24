#pragma once

// Call in the executable directory before world.dll or Wicked initialization.
void verify_runtime();

// Display a UTF-8 error message via MessageBoxW so Chinese diagnostics render cleanly.
void show_error_box(const char* utf8_message, const wchar_t* title);
