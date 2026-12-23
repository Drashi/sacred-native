#pragma once
#include "../process/control.h"

namespace sacred {
// SACRED_GRANNY_THREADS=N (2..8): the animation update of granny.dll (the control and model loops under
// GrannyAdvanceTime) runs on N threads; =verify:N[:P] also checks every Pth (default 64th) update against the
// original in a forked copy of the process; =1 runs the original loops and reports their time (the reference for
// the run_us statistic); 0: no stand-ins; unset: half the host's cores, 2 to 6 (none below 4 cores); never more than
// the host's cores. runtime/granny/threads.cpp holds the argument. With N >= 2 models nobody looks at are not posed
// (runtime/granny/poses.cpp; SACRED_GRANNY_POSES=0 poses them all).
void install_granny_threads(Control& control);
}
