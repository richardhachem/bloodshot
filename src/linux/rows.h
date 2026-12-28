#pragma once

// No carry between rows. Capture state explicitly, never via caller TLS.
#pragma GCC visibility push(hidden)
typedef void (*RowFn)(void *context,unsigned index);
void bs_rows(unsigned count,RowFn fn,void *context);
// CPUs this process may use, 1 to 32: the size of the bs_rows team, caller included.
unsigned bs_cpu_budget(void);
#pragma GCC visibility pop
