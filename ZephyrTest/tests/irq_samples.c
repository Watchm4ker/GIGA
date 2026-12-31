#include <assert.h>
#define CONFIG_NUM_IRQS 126
#include "irq_samples.h"

int main(void)
{
	struct irq_samples s = {0};
	const uint32_t deadline = UINT32_MAX - 200000U;
	const uint32_t ms = 1000U * WATCH_COUNTS_US;

	/* Flag off, just short of one millisecond, then an exact hit across wrap. */
	irq_sample_record(&s, deadline, deadline - ms, false, 0, 1, true);
	irq_sample_record(&s, deadline + ms - 1, deadline, true, 0, 2, true);
	assert(s.overdue == 0);
	irq_sample_record(&s, deadline + ms, deadline, true, 0, 3, true);
	assert(s.overdue == 1 && s.gaps == 0 && s.vector[0].masked == 1);
	assert(s.vector[0].pc == 3 && s.vector[0].worst == ms);
	/* Multiple observations can describe one delay. Keep the worst PC. */
	irq_sample_record(&s, deadline + 3 * ms, deadline, true, 73, 4, false);
	irq_sample_record(&s, deadline + 4 * ms, deadline, true, 73, 5, true);
	irq_sample_record(&s, deadline + 5 * ms, deadline + 3 * ms, true, 73, 6, false);
	assert(s.vector[73].hits == 3 && s.vector[73].masked == 1);
	assert(s.vector[73].pc == 5 && s.vector[73].worst == 4 * ms);
	assert(s.gaps == 1 && s.max_gap == 2 * ms);
	/* Ignore a stale flag with a future deadline and an out-of-range vector. */
	irq_sample_record(&s, deadline + 6 * ms, deadline + 7 * ms, true, 73, 7, true);
	irq_sample_record(&s, deadline + 7 * ms, deadline, true, WATCH_VECTORS, 8, true);
	assert(s.count == 8 && s.overdue == 4);
	return 0;
}
