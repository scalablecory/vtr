// Compiled by asm_check.py (barrier_asm_check) for several targets, never linked: each
// function is checked for the instructions its barrier must emit.
#include <vtr/barrier/dma.hpp>
#if defined(VTR_PROBE_VIRTIO)
#include <vtr/virtio/virtqueue.hpp>
#endif

extern "C" {
void probe_wmb() { vtr::barrier::dma_wmb(); }
void probe_rmb() { vtr::barrier::dma_rmb(); }
void probe_mb() { vtr::barrier::dma_mb(); }

#if defined(VTR_PROBE_VIRTIO)
// A ring driver's paths as compiled: the virtqueue is the one ring that is not a template
// over a bus, so it stands for the others (their sources are checked for the calls).
void probe_virtio_publish(vtr::virtio::split_queue* q, unsigned short head) { q->publish(head); }
bool probe_virtio_needs_notify(vtr::virtio::split_queue* q) { return q->needs_notify(); }
bool probe_virtio_has_used(const vtr::virtio::split_queue* q) { return q->has_used(); }
#endif
}
