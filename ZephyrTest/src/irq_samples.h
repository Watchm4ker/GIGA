/* Integer-only accounting shared by the TIM7 observer and host tests. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define WATCH_PERIOD_US 997U
#define WATCH_COUNTS_US 240U
#define WATCH_VECTORS (16U + CONFIG_NUM_IRQS)

struct irq_bucket {
	uint32_t hits, masked, worst, pc;
};

struct irq_samples {
	uint32_t previous, count, gaps, max_gap, overdue;
	struct irq_bucket vector[WATCH_VECTORS];
};

static inline void irq_sample_record(volatile struct irq_samples *s,
				    uint32_t now, uint32_t compare, bool pending,
				    uint32_t vector, uint32_t pc, bool masked)
{
	uint32_t gap = now - s->previous;

	if (s->count) {
		s->gaps += gap >= 2U * WATCH_PERIOD_US * WATCH_COUNTS_US;
		if (gap > s->max_gap) s->max_gap = gap;
	}
	s->previous = now;
	s->count++;

	/* A superseded flag can coexist briefly with a new future compare.
	 * TIM5 schedules at most half a counter period into the future.
	 */
	uint32_t lag = now - compare;

	if (!pending || lag > INT32_MAX || lag < 1000U * WATCH_COUNTS_US ||
	    vector >= WATCH_VECTORS) return;
	volatile struct irq_bucket *b = &s->vector[vector];

	s->overdue++;
	b->hits++;
	b->masked += masked;
	if (lag > b->worst) {
		b->worst = lag;
		b->pc = pc;
	}
}
