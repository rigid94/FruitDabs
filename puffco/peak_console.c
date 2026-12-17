/* Start the session on the console's own Bluetooth chip. PS5 build only. */
#include "bt_usb.h"
#include "peak_internal.h"

int peak_session_start_console(peak_session *ps)
{
    bt_transport tp = bt_ps5_transport(peak_session_bt_line, ps);

    return peak_session_start(ps, &tp);
}
