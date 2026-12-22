/* The C API's header compiles as C (embed_c_test links this file). */
#include <yurba/embed/c.h>

int ye_c_header_compiles(void)
{
	ye_event e;
	e.type = YE_EVENT_MESSAGE;
	e.number = YE_MOD_CTRL | YE_MOD_SHIFT;
	(void) e;
	return YE_API_VERSION + YE_BUTTON_LEFT;
}
