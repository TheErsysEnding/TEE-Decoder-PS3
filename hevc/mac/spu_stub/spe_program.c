/* TEE HEVC - the SPU entropy program (hevc/ps3/spu_entropy/source/main.c) built for the Mac with the stand-in SPU
 * headers of this folder, as one translation unit of its own (the program's HEVC_SPU build of the shared sources must
 * not meet the Mac model's), and the stand-ins' state: the DMAs in flight, the main memory regions, the answer.
 * hevc/mac/spu_entropy_sim.c calls spe_sim_job for every job, as the program's mailbox loop would. */
#define main spe_program_main
#include "../../ps3/spu_entropy/source/main.c"
#undef main

#include "spe_program.h"

uint32_t stub_decrementer = 0xFFFFFFFFu;
int stub_poison_gets = 0;                    /* (the entropy program: a get's bytes stay until its wait) */
uint64_t stub_dma_bytes_in, stub_dma_bytes_out, stub_dmas;
stub_dma stub_pending[STUB_MAX_PENDING];
int stub_npending;
uint32_t stub_tag_mask;

#define STUB_MAX_REGIONS 16
static struct {
	uint64_t lo, hi;
} regions[STUB_MAX_REGIONS];
static int nregions;
static uint32_t answer_port, answer_d0, answer_d1;
static int answered;

void stub_region_clear(void)
{
	nregions = 0;
}

void stub_region_add(const void *p, size_t size)
{
	if (!p || !size)
		return;
	if (nregions >= STUB_MAX_REGIONS) {
		fprintf(stderr, "SPU STUB: too many main memory regions\n");
		abort();
	}
	regions[nregions].lo = (uint64_t)(uintptr_t)p;
	regions[nregions].hi = (uint64_t)(uintptr_t)p + size;
	nregions++;
}

int stub_region_ok(uint64_t ea, uint32_t size)
{
	for (int i = 0; i < nregions; i++)
		if (ea >= regions[i].lo && ea + size <= regions[i].hi)
			return 1;
	return 0;
}

void stub_answer(uint32_t port, uint32_t data0, uint32_t data1)
{
	if (stub_npending) {
		fprintf(stderr, "SPU STUB: the program answers with %d DMAs in flight (first: tag %u, %u bytes)\n",
		        stub_npending, stub_pending[0].tag, stub_pending[0].size);
		abort();
	}
	answer_port = port;
	answer_d0 = data0;
	answer_d1 = data1;
	answered = 1;
}

static int started;

uint32_t spe_sim_job(uint64_t ea, uint32_t *data1)
{
	if (!started) {
		/* main()'s start: the decrementer written, the tables built */
		spu_write_decrementer(0xFFFFFFFFu);
		hevc_ctu_tables();
		t_done = spu_read_decrementer();
		started = 1;
	}
	answered = 0;
	spe_take_job(ea, spu_read_decrementer());
	if (!answered || answer_port != THP_EVENT_PORT) {
		fprintf(stderr, "SPU STUB: the program did not answer on port %u\n", THP_EVENT_PORT);
		abort();
	}
	if (data1)
		*data1 = answer_d1;
	return answer_d0;
}

void spe_sim_dma_stats(uint64_t *in, uint64_t *out, uint64_t *n)
{
	*in = stub_dma_bytes_in;
	*out = stub_dma_bytes_out;
	*n = stub_dmas;
}

size_t spe_sim_ls_bytes(void)
{
	/* the program's static local store use as the Mac sees it (no code): its buffers and tables */
	return sizeof(job) + sizeof(res) + sizeof(ring) + sizeof(cbuf) + sizeof(colin) + sizeof(colout) + sizeof(hevc_nbw) +
	       sizeof(hevc_ctu_ctx) + sizeof(hevc_ctu_wpp) + sizeof(hevc_cabac_lpsq) + sizeof(hevc_cabac_nextq) +
	       sizeof(scan_xy) + sizeof(scan_pos) + sizeof(sig_ctx_tab);
}
