/* Loops forever: with cooperative scheduling this would freeze the machine. */
int main(void) { volatile unsigned long i = 0; for (;;) i++; }
