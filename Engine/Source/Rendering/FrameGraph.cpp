// reference: https://www.gdcvault.com/play/1024612/FrameGraph-Extensible-Rendering-Architecture-in
// reference: https://www.gdcvault.com/play/1024045/FrameGraph-Extensible-Rendering-Architecture-in

#include <limits>
#include <Lyra/Rendering/FrameGraph.h>
#include <Lyra/Rendering/ResourceRetire.h>
#include <Lyra/Rendering/FrameGraphMemory.h>

using namespace lyra;

FrameGraph::~FrameGraph() = default;

void FrameGraph::execute(FrameGraphContext* context, FrameGraphAllocator* allocator)
{
    assert(allocator && "FrameGraph::execute requires a valid FrameGraphAllocator");

    ResourceRetire* retire = allocator->get_retire();
    if (context && context->device.valid()) {
        assert(retire != nullptr && "FrameGraph::execute with a valid GPUDevice requires FrameGraphAllocator to have a ResourceRetire");
        if (allocator->get_device().valid()) {
            assert(allocator->get_device().rhi == context->device.rhi && "FrameGraph::execute device does not match FrameGraphAllocator owning device");
        }
    }

    registry.reset(resources.size());
    for (auto& resource : resources) {
        registry.put(resource.rsid, resource.entry);
        for (const auto& [version, _] : resource.version_producers) {
            registry.put_version(resource.rsid, version, resource.entry);
        }
    }

    auto resolve_physical_id = [&](const FrameGraphResource& res) -> uint {
        if (!res.valid() || res.id >= resources.size()) {
            return ~0u;
        }
        return resources.at(res.id).physical_id;
    };

    auto pass_touches_pid = [&](const FrameGraphPassNode& pass, uint target_pid, bool write_or_present_only) -> bool {
        if (target_pid == ~0u) return false;
        for (const auto& write : pass.writes) {
            if (write.resource.id < resources.size() && resources.at(write.resource.id).physical_id == target_pid) {
                return true;
            }
        }
        for (const auto& read : pass.reads) {
            if (write_or_present_only && read.read_op != FrameGraphReadOp::PRESENT) {
                continue;
            }
            if (read.resource.id < resources.size() && resources.at(read.resource.id).physical_id == target_pid) {
                return true;
            }
        }
        return false;
    };

    if (!has_multi_queue || !context || !context->device.valid()) {
        FrameGraphBarrierBatch barriers;

        ulong frame_timeline = allocator->get_timeline().submitted(GPUQueueType::DEFAULT) + 1;

        Vector<usize> wait_exec_idx;
        Vector<usize> signal_exec_idx;
        usize         first_active_idx = ~0ull;
        usize         last_active_idx  = ~0ull;

        for (usize i = 0; i < execution_order.size(); ++i) {
            if (!passes.at(execution_order[i]).active()) continue;
            if (first_active_idx == ~0ull) first_active_idx = i;
            last_active_idx = i;
        }

        if (context && context->cmdlist.handle.valid()) {
            wait_exec_idx.reserve(context->external_waits.size());
            for (const auto& w : context->external_waits) {
                uint  pid   = resolve_physical_id(w.resource);
                usize found = ~0ull;
                if (pid != ~0u) {
                    for (usize i = 0; i < execution_order.size(); ++i) {
                        const auto& pass = passes.at(execution_order[i]);
                        if (pass.active() && pass_touches_pid(pass, pid, false)) {
                            found = i;
                            break;
                        }
                    }
                }
                wait_exec_idx.push_back(found != ~0ull ? found : first_active_idx);
            }

            signal_exec_idx.reserve(context->external_signals.size());
            for (const auto& s : context->external_signals) {
                uint  pid   = resolve_physical_id(s.resource);
                usize found = ~0ull;
                if (pid != ~0u) {
                    for (usize i = execution_order.size(); i-- > 0;) {
                        const auto& pass = passes.at(execution_order[i]);
                        if (pass.active() && pass_touches_pid(pass, pid, true)) {
                            found = i;
                            break;
                        }
                    }
                    if (found == ~0ull) {
                        for (usize i = execution_order.size(); i-- > 0;) {
                            const auto& pass = passes.at(execution_order[i]);
                            if (pass.active() && pass_touches_pid(pass, pid, false)) {
                                found = i;
                                break;
                            }
                        }
                    }
                }
                signal_exec_idx.push_back(found != ~0ull ? found : last_active_idx);
            }
        }

        if (context && context->cmdlist.handle.valid() && first_active_idx == ~0ull) {
            for (const auto& w : context->external_waits) {
                if (w.fence.valid()) {
                    context->cmdlist.wait(w.fence, w.sync);
                }
            }
        }

        for (usize i = 0; i < execution_order.size(); ++i) {
            uint  psid = execution_order[i];
            auto& pass = passes.at(psid);
            if (!pass.active()) continue;

            // emit external waits attached to this pass before barriers/execution
            if (context && context->cmdlist.handle.valid()) {
                for (usize wi = 0; wi < context->external_waits.size(); ++wi) {
                    if (wait_exec_idx[wi] == i && context->external_waits[wi].fence.valid()) {
                        context->cmdlist.wait(context->external_waits[wi].fence, context->external_waits[wi].sync);
                    }
                }
            }

            // create physical resources that become active in this pass
            for (uint pid : pass.creates) {
                physical_resources.at(pid)->create(allocator, GPUQueueType::DEFAULT);
            }

            // pre-read
            for (auto& read : pass.reads) {
                auto& resource = resources.at(read.resource.id);
                resource.entry->pre_read(context, pass.entry.get(), read.read_op, &barriers);
            }

            // pre-write
            for (auto& write : pass.writes) {
                auto& resource = resources.at(write.resource.id);
                resource.entry->pre_write(context, pass.entry.get(), write.write_op, &barriers);
            }

            // flush batched barriers before executing the pass
            barriers.submit(context ? context->cmdlist : GPUCommandBuffer{});

            // debug marker push
            if (context && context->cmdlist.handle.valid() && pass.entry) {
                context->cmdlist.push_debug_group(pass.entry->name.c_str());
            }

            // execute pass callback
            if (pass.entry && pass.entry->callback) {
                std::invoke(pass.entry->callback, registry, context);
            }

            // debug marker pop
            if (context && context->cmdlist.handle.valid() && pass.entry) {
                context->cmdlist.pop_debug_group();
            }

            // delete physical resources whose lifetime ends in this pass
            for (uint pid : pass.deletes) {
                physical_resources.at(pid)->destroy(allocator, GPUQueueType::DEFAULT, frame_timeline);
            }

            // emit external signals attached to this pass after barriers/execution
            if (context && context->cmdlist.handle.valid()) {
                for (usize si = 0; si < context->external_signals.size(); ++si) {
                    if (signal_exec_idx[si] == i && context->external_signals[si].fence.valid()) {
                        context->cmdlist.signal(context->external_signals[si].fence, context->external_signals[si].sync);
                    }
                }
            }
        }

        if (context && context->cmdlist.handle.valid() && last_active_idx == ~0ull) {
            for (const auto& s : context->external_signals) {
                if (s.fence.valid()) {
                    context->cmdlist.signal(s.fence, s.sync);
                }
            }
        }

        if (context && context->device.valid() && context->cmdlist.handle.valid()) {
            allocator->get_timeline().signal(context->device, context->cmdlist, GPUQueueType::DEFAULT);
        }
        return;
    }

    // multi-queue execution path
    Vector<GPUFence> sync_fences;
    sync_fences.reserve(sync_points.size());
    for (usize i = 0; i < sync_points.size(); ++i) {
        sync_fences.push_back(context->device.create_fence());
    }

    Vector<usize> wait_batch_idx;
    Vector<usize> signal_batch_idx;
    if (!batches.empty()) {
        wait_batch_idx.reserve(context->external_waits.size());
        for (const auto& w : context->external_waits) {
            uint  pid   = resolve_physical_id(w.resource);
            usize found = ~0ull;
            if (pid != ~0u) {
                for (usize bi = 0; bi < batches.size() && found == ~0ull; ++bi) {
                    for (uint psid : batches[bi].passes) {
                        const auto& pass = passes.at(psid);
                        if (pass.active() && pass_touches_pid(pass, pid, false)) {
                            found = bi;
                            break;
                        }
                    }
                }
            }
            wait_batch_idx.push_back(found != ~0ull ? found : 0);
        }

        signal_batch_idx.reserve(context->external_signals.size());
        for (const auto& s : context->external_signals) {
            uint  pid   = resolve_physical_id(s.resource);
            usize found = ~0ull;
            if (pid != ~0u) {
                for (usize bi = batches.size(); bi-- > 0 && found == ~0ull;) {
                    for (uint psid : batches[bi].passes) {
                        const auto& pass = passes.at(psid);
                        if (pass.active() && pass_touches_pid(pass, pid, true)) {
                            found = bi;
                            break;
                        }
                    }
                }
                if (found == ~0ull) {
                    for (usize bi = batches.size(); bi-- > 0 && found == ~0ull;) {
                        for (uint psid : batches[bi].passes) {
                            const auto& pass = passes.at(psid);
                            if (pass.active() && pass_touches_pid(pass, pid, false)) {
                                found = bi;
                                break;
                            }
                        }
                    }
                }
            }
            signal_batch_idx.push_back(found != ~0ull ? found : batches.size() - 1);
        }
    }

    GPUCommandBuffer original_cmdlist = context->cmdlist;

    struct MultiQueueGuard
    {
        FrameGraphContext* ctx;
        ResourceRetire*    retire;
        GPUCommandBuffer   saved_cmdlist;
        Vector<GPUFence>&  fences;

        ~MultiQueueGuard()
        {
            ctx->cmdlist = saved_cmdlist;
            for (auto& fence : fences) {
                if (fence.valid()) {
                    retire->retire(fence);
                }
            }
        }
    } guard{context, retire, original_cmdlist, sync_fences};

    Vector<GPUQueueType> last_queue(physical_resources.size(), GPUQueueType::DEFAULT);
    Vector<ulong>        last_timeline(physical_resources.size(), 0);

    for (usize bi = 0; bi < batches.size(); ++bi) {
        auto&            batch     = batches[bi];
        GPUCommandBuffer batch_cmd = context->device.create_command_buffer({.queue = batch.queue_type});
        context->cmdlist           = batch_cmd;

        ulong batch_timeline = allocator->get_timeline().submitted(batch.queue_type) + 1;

        // wait on external dependencies whose first consumer is in this batch
        for (usize wi = 0; wi < context->external_waits.size(); ++wi) {
            if (wait_batch_idx[wi] == bi && context->external_waits[wi].fence.valid()) {
                batch_cmd.wait(context->external_waits[wi].fence, context->external_waits[wi].sync);
            }
        }

        // wait on cross-queue sync points before executing batch
        for (uint s_id : batch.wait_syncs) {
            batch_cmd.wait(sync_fences.at(s_id), GPUBarrierSync::ALL);
        }

        FrameGraphBarrierBatch barriers;

        for (uint psid : batch.passes) {
            auto& pass = passes.at(psid);
            if (!pass.active()) continue;

            // create physical resources that become active in this pass
            for (uint pid : pass.creates) {
                physical_resources.at(pid)->create(allocator, batch.queue_type);
                last_queue[pid]    = batch.queue_type;
                last_timeline[pid] = batch_timeline;
            }

            // pre-read
            for (auto& read : pass.reads) {
                auto& resource = resources.at(read.resource.id);
                resource.entry->pre_read(context, pass.entry.get(), read.read_op, &barriers);
                if (resource.physical_id < physical_resources.size()) {
                    last_queue[resource.physical_id]    = batch.queue_type;
                    last_timeline[resource.physical_id] = batch_timeline;
                }
            }

            // pre-write
            for (auto& write : pass.writes) {
                auto& resource = resources.at(write.resource.id);
                resource.entry->pre_write(context, pass.entry.get(), write.write_op, &barriers);
                if (resource.physical_id < physical_resources.size()) {
                    last_queue[resource.physical_id]    = batch.queue_type;
                    last_timeline[resource.physical_id] = batch_timeline;
                }
            }

            // flush batched barriers before executing the pass
            barriers.submit(batch_cmd);

            // debug marker push
            if (batch_cmd.handle.valid() && pass.entry) {
                batch_cmd.push_debug_group(pass.entry->name.c_str());
            }

            // execute pass callback
            if (pass.entry && pass.entry->callback) {
                std::invoke(pass.entry->callback, registry, context);
            }

            // debug marker pop
            if (batch_cmd.handle.valid() && pass.entry) {
                batch_cmd.pop_debug_group();
            }

            // delete physical resources whose lifetime ends in this pass
            for (uint pid : pass.deletes) {
                physical_resources.at(pid)->destroy(allocator, batch.queue_type, batch_timeline);
            }
        }

        // signal cross-queue sync points after executing batch
        for (uint s_id : batch.signal_syncs) {
            batch_cmd.signal(sync_fences.at(s_id), GPUBarrierSync::ALL);
        }

        // signal external dependencies after the final writer/present transition in this batch
        for (usize si = 0; si < context->external_signals.size(); ++si) {
            if (signal_batch_idx[si] == bi && context->external_signals[si].fence.valid()) {
                batch_cmd.signal(context->external_signals[si].fence, context->external_signals[si].sync);
            }
        }

        // signal per-queue GPU timeline for deferred retirement & cross-queue allocator safety
        allocator->get_timeline().signal(context->device, batch_cmd, batch.queue_type);

        // submit completed batch command buffer
        batch_cmd.submit();
    }

    // destroy transient physical resources whose lifetimes could overlap unsynchronized batches
    for (uint pid : deferred_deletes) {
        physical_resources.at(pid)->destroy(allocator, last_queue[pid], last_timeline[pid]);
    }
}

void FrameGraph::compile()
{
    // pass.refcnt++ for every resource write
    for (auto& pass : passes)
        pass.refcnt = static_cast<uint>(pass.writes.size());

    // resource.refcnt++ for every resource read
    for (auto& resource : resources)
        resource.refcnt = static_cast<uint>(resource.consumers.size());

    // identify resources with refcnt == 0 and push them on a stack
    Stack<uint> unused_resources;
    for (auto& resource : resources)
        if (resource.refcnt == 0)
            unused_resources.push(resource.rsid);

    // cull unused passes and resources
    while (!unused_resources.empty()) {
        uint rsid = unused_resources.top();
        unused_resources.pop();

        // pop a resource and decrement refcnt of its producer
        auto& resource = resources.at(rsid);
        for_all_producers(resource, [&](auto& pass) {
            if (pass.entry && pass.entry->preserved()) return;
            if (--pass.refcnt > 0) return;

            // decrement ref counts of resources that it reads if producer.refcnt == 0
            for (auto& res : pass.reads) {
                auto& res_node = resources.at(res.resource.id);
                if (--res_node.refcnt == 0)
                    unused_resources.push(res_node.rsid);
            }
        });
    }

    constexpr uint invalid_pass = std::numeric_limits<uint>::max();

    // topological sort on active passes using Kahn's algorithm
    Vector<uint> in_degree(passes.size(), 0);

    HashMap<uint, HashSet<uint>> adj;
    for (uint p = 0; p < passes.size(); ++p) {
        auto& pass = passes[p];
        if (!pass.active()) continue;

        // 1. Read-after-Write dependencies:
        // Pass p reads a resource at a specific version. It depends on the pass that produced that version.
        for (auto& read : pass.reads) {
            auto& res = resources.at(read.resource.id);
            if (auto it = res.version_producers.find(read.resource.version); it != res.version_producers.end()) {
                uint prod = it->second;
                if (prod != invalid_pass && prod != p && passes.at(prod).active()) {
                    if (adj[prod].insert(p).second) {
                        in_degree[p]++;
                    }
                }
            } else if (res.creator_pass != invalid_pass && res.creator_pass != p && passes.at(res.creator_pass).active()) {
                if (adj[res.creator_pass].insert(p).second) {
                    in_degree[p]++;
                }
            }
        }

        // 2. Write dependencies:
        // Pass p writes to a resource at write.resource.version, producing version + 1.
        for (auto& write : pass.writes) {
            auto& res = resources.at(write.resource.id);

            // Previous producer dependency (Write-after-Write)
            if (auto it = res.version_producers.find(write.resource.version); it != res.version_producers.end()) {
                uint prev_prod = it->second;
                if (prev_prod != invalid_pass && prev_prod != p && passes.at(prev_prod).active()) {
                    if (adj[prev_prod].insert(p).second) {
                        in_degree[p]++;
                    }
                }
            }

            // Write-after-Read hazard:
            // Any active pass that read this exact version must complete before pass p overwrites it!
            if (auto it = res.version_consumers.find(write.resource.version); it != res.version_consumers.end()) {
                for (uint consumer : it->second) {
                    if (consumer != p && passes.at(consumer).active()) {
                        if (adj[consumer].insert(p).second) {
                            in_degree[p]++;
                        }
                    }
                }
            }
        }
    }

    Deque<uint> q;
    for (uint p = 0; p < passes.size(); ++p) {
        if (passes[p].active() && in_degree[p] == 0) {
            q.push_back(p);
        }
    }

    execution_order.clear();
    while (!q.empty()) {
        uint u = q.front();
        q.pop_front();
        execution_order.push_back(u);

        if (auto it = adj.find(u); it != adj.end()) {
            for (uint v : it->second) {
                if (--in_degree[v] == 0) {
                    q.push_back(v);
                }
            }
        }
    }

    // verify all active passes were scheduled (DAG cycle detection)
    uint active_count = 0;
    for (auto& pass : passes) {
        if (pass.active()) active_count++;
    }
    assert(execution_order.size() == active_count && "FrameGraph: Cycle detected in render pass dependencies!");

    // identify if any active pass runs on a non-default queue (compute or transfer)
    has_compute_queue = false;
    has_multi_queue   = false;
    for (uint psid : execution_order) {
        GPUQueueType q_type = passes.at(psid).get_queue();
        if (q_type == GPUQueueType::COMPUTE) {
            has_compute_queue = true;
            has_multi_queue   = true;
        } else if (q_type != GPUQueueType::DEFAULT) {
            has_multi_queue = true;
        }
    }

    batches.clear();
    sync_points.clear();

    if (!has_multi_queue) {
        if (!execution_order.empty()) {
            FrameGraphQueueBatch batch;
            batch.batch_id   = 0;
            batch.queue_type = GPUQueueType::DEFAULT;
            batch.passes     = execution_order;
            batches.push_back(std::move(batch));
        }
    } else {
        // collect cross-queue dependency edges
        HashMap<uint, Vector<uint>> pass_signals;
        HashMap<uint, Vector<uint>> pass_waits;

        for (uint u : execution_order) {
            auto it = adj.find(u);
            if (it == adj.end()) continue;
            GPUQueueType q_u = passes.at(u).get_queue();

            for (uint v : it->second) {
                if (!passes.at(v).active()) continue;
                GPUQueueType q_v = passes.at(v).get_queue();

                if (q_u != q_v) {
                    uint                sync_id = static_cast<uint>(sync_points.size());
                    FrameGraphSyncPoint sp;
                    sp.sync_id    = sync_id;
                    sp.from_queue = q_u;
                    sp.to_queue   = q_v;
                    sp.from_pass  = u;
                    sp.to_pass    = v;
                    sync_points.push_back(sp);

                    pass_signals[u].push_back(sync_id);
                    pass_waits[v].push_back(sync_id);
                }
            }
        }

        // partition topological execution order into non-empty queue batches
        for (uint psid : execution_order) {
            GPUQueueType q_type    = passes.at(psid).get_queue();
            bool         has_waits = pass_waits.contains(psid);

            bool need_new_batch = batches.empty() ||
                                  batches.back().queue_type != q_type ||
                                  has_waits ||
                                  !batches.back().signal_syncs.empty();

            if (need_new_batch) {
                FrameGraphQueueBatch new_batch;
                new_batch.batch_id   = static_cast<uint>(batches.size());
                new_batch.queue_type = q_type;
                batches.push_back(std::move(new_batch));
            }

            auto& current_batch = batches.back();
            current_batch.passes.push_back(psid);

            if (auto it = pass_waits.find(psid); it != pass_waits.end()) {
                for (uint s_id : it->second) {
                    if (std::find(current_batch.wait_syncs.begin(), current_batch.wait_syncs.end(), s_id) == current_batch.wait_syncs.end()) {
                        current_batch.wait_syncs.push_back(s_id);
                    }
                }
            }
            if (auto it = pass_signals.find(psid); it != pass_signals.end()) {
                for (uint s_id : it->second) {
                    if (std::find(current_batch.signal_syncs.begin(), current_batch.signal_syncs.end(), s_id) == current_batch.signal_syncs.end()) {
                        current_batch.signal_syncs.push_back(s_id);
                    }
                }
            }
        }
    }

    // determine physical resource lifetimes based on actual execution order
    for (auto& pass : passes) {
        pass.creates.clear();
        pass.deletes.clear();
    }
    deferred_deletes.clear();

    struct PhysicalLifetime
    {
        usize first_idx  = ~0ull;
        usize last_idx   = 0;
        uint  first_pass = ~0u;
        uint  last_pass  = ~0u;
        bool  has_access = false;
    };

    Vector<PhysicalLifetime> physical_lifetimes(physical_resources.size());
    Vector<Vector<usize>>    physical_accesses(physical_resources.size());
    for (usize i = 0; i < execution_order.size(); ++i) {
        uint  psid = execution_order[i];
        auto& pass = passes.at(psid);

        auto update_physical = [&](uint rsid) {
            auto& res = resources.at(rsid);
            uint  pid = res.physical_id;
            if (pid < physical_lifetimes.size()) {
                auto& lt      = physical_lifetimes[pid];
                lt.has_access = true;
                if (i < lt.first_idx) {
                    lt.first_idx  = i;
                    lt.first_pass = psid;
                }
                if (i >= lt.last_idx) {
                    lt.last_idx  = i;
                    lt.last_pass = psid;
                }
                auto& acc = physical_accesses[pid];
                if (acc.empty() || acc.back() != i) {
                    acc.push_back(i);
                }
            }
        };

        for (auto& read : pass.reads)
            update_physical(read.resource.id);
        for (auto& write : pass.writes)
            update_physical(write.resource.id);
    }

    const usize     n_exec = execution_order.size();
    Vector<uint8_t> hb_matrix;
    auto            hb = [&](usize i, usize j) -> bool {
        return hb_matrix[i * n_exec + j] != 0;
    };

    if (has_multi_queue && n_exec > 0) {
        hb_matrix.assign(n_exec * n_exec, 0);
        for (usize i = 0; i < n_exec; ++i) {
            uint         u   = execution_order[i];
            GPUQueueType q_u = passes.at(u).get_queue();
            auto         it  = adj.find(u);
            for (usize j = i + 1; j < n_exec; ++j) {
                uint v = execution_order[j];
                if (q_u == passes.at(v).get_queue() || (it != adj.end() && it->second.contains(v))) {
                    hb_matrix[i * n_exec + j] = 1;
                }
            }
        }
        // transitive closure over topological order
        for (usize k = 0; k < n_exec; ++k) {
            for (usize i = 0; i < k; ++i) {
                if (hb_matrix[i * n_exec + k]) {
                    for (usize j = k + 1; j < n_exec; ++j) {
                        if (hb_matrix[k * n_exec + j]) {
                            hb_matrix[i * n_exec + j] = 1;
                        }
                    }
                }
            }
        }
    }

    Vector<ResourceLifetimeInterval> intervals(physical_lifetimes.size());
    for (usize pid = 0; pid < physical_lifetimes.size(); ++pid) {
        auto& lt = physical_lifetimes[pid];
        if (lt.has_access && physical_resources.at(pid)->type == FrameGraphResourceType::TRANSIENT) {
            passes.at(lt.first_pass).creates.push_back(static_cast<uint>(pid));

            bool safe_immediate_delete = true;
            if (has_multi_queue) {
                for (usize j = lt.last_idx + 1; j < n_exec; ++j) {
                    if (!hb(lt.last_idx, j)) {
                        safe_immediate_delete = false;
                        break;
                    }
                }
            }

            if (safe_immediate_delete) {
                passes.at(lt.last_pass).deletes.push_back(static_cast<uint>(pid));
            } else {
                deferred_deletes.push_back(static_cast<uint>(pid));
            }

            intervals[pid].physical_id = static_cast<uint>(pid);
            intervals[pid].start_pass  = static_cast<uint>(lt.first_idx);
            intervals[pid].end_pass    = static_cast<uint>(lt.last_idx);
            intervals[pid].is_active   = true;
        }
    }

    MemoryAliasingPlan plan;
    if (has_multi_queue && n_exec > 0) {
        plan = FrameGraphMemoryPlanner::compute_plan(intervals, [&](uint pid_a, uint pid_b) -> bool {
            const auto& acc_a = physical_accesses[pid_a];
            const auto& acc_b = physical_accesses[pid_b];
            for (usize ia : acc_a) {
                for (usize ib : acc_b) {
                    if (ia >= ib || !hb(ia, ib)) {
                        return false;
                    }
                }
            }
            return !acc_a.empty() && !acc_b.empty();
        });
    } else {
        plan = FrameGraphMemoryPlanner::compute_plan(intervals);
    }

    for (usize pid = 0; pid < physical_resources.size(); ++pid) {
        if (intervals[pid].is_active) {
            physical_resources[pid]->set_memory_hint(plan.resource_hints[pid]);
        }
    }
}

bool FrameGraph::has_cycles() const
{
    uint active_count = 0;
    for (auto& pass : passes) {
        if (pass.active()) active_count++;
    }
    return execution_order.size() != active_count;
}
