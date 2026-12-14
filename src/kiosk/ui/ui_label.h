#ifndef DOSBOX_KIOSK_UI_LABEL_H
#define DOSBOX_KIOSK_UI_LABEL_H

#include <cstddef>
#include <string>

// Dear ImGui reads "##" in a widget label as "show nothing after this" and "###" as "the ID
// starts here", so text a user typed (a media group, a title, a machine name) must not reach a
// label as it is: a name with "##" in it loses its end, and two widgets labelled from the same
// name share an ID.

// The text as ImGui shows it in full: a zero-width space (U+200B, in the embedded font) after
// each '#' that another '#' or the end of the text follows. For combo previews and labels.
std::string KioskDisplayText(const std::string& text);

// A widget label that shows the text in full and whose ID never depends on it:
// KioskDisplayText(text) + "###" + id_scope + "_" + index.
std::string KioskLabel(const std::string& text, const char* id_scope, size_t index);

// ImGui::PushID for a stored key (a group name) hashed as plain bytes: PushID(const char*) would
// read "###" in it as an ID marker, so "A###B" and "B" would share a scope. Pop with ImGui::PopID.
void KioskPushKeyId(const std::string& key);

#endif // DOSBOX_KIOSK_UI_LABEL_H
