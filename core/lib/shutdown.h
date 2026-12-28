#pragma once

/* The value that vpower sends with its signal to process 1 (sigqueue) when the person asked for the power off or the restart with a
   click in the desktop. They saw it and could use it, so this start worked, however short it was: vinit resets the rollback counter. */
#define SHUTDOWN_BY_CLICK 0x0c11c4
