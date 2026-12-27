#pragma once

#include "DocumentCore/Module.h"

#include <string>
#include <vector>

// The PowerPoint edit module's new presentations: a blank one, and
// templates made the way PowerPoint makes presentations (a theme, a slide
// master with its layouts, and slides whose text sits in the layouts'
// placeholders), so they open and edit as ordinary presentations anywhere.
// Slides are 16:9 widescreen whatever paper is chosen: presentations
// aren't printed on paper.
namespace PPTXEdit::Templates {

std::vector<DocumentCore::DocumentTemplate> List();

// A whole .pptx file for the template; an empty or unknown id is a blank
// presentation of one title slide.
std::string Build(const std::string &id);

} // namespace PPTXEdit::Templates
