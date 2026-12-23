// deepread.c polls the bridge's link between a long record's pieces: nothing here, unless a test counts the calls
void uart_link_poll(void);
__attribute__((weak)) void uart_link_poll(void) {}
