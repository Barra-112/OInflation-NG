#pragma once
// On-screen status widget, drawn by PrismaUI (PrismaUI/views/OInflation/widget.html).
namespace OInf::Widget
{
	void Init();           // game data loaded: connect to PrismaUI (does nothing if it is not installed)
	void Reset();          // new game / load: hide and forget the timers
	bool Available();
	void ToggleVisible();  // show / hide
	void StartEdit();      // mouse editing (starts as soon as no menu pauses the game)
	void Preview();        // called every frame by the menu page while "Preview" is ticked
}
