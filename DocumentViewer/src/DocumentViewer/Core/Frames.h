#pragma once

// The window is drawn only when something asks for it (Ferret's
// ClientControlsRender): after input, when a page is rendered, while
// something moves, and when a timer is due. Anything that changes what's on
// screen asks here.
namespace DocumentViewer::Frames {

// A frame now, or once seconds have passed. Any thread may ask; asks made
// during a frame are for the next one. Each frame asks again for what it
// still needs, so a timer only has to ask for its next moment.
void Request(float seconds = 0.0f);

} // namespace DocumentViewer::Frames
