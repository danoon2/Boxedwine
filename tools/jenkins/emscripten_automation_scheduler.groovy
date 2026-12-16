import com.cloudbees.groovy.cps.NonCPS

// Only serializable maps, lists and primitives cross Pipeline suspension points.
// These short controller-side operations perform no Pipeline steps: choosing
// work and recording its ownership must not yield between parallel branches.
@NonCPS
Map createQueue(Map manifest, Map eligibleNodes) {
    def targets = ['st', 'mt', 'jit', 'mtjit']
    def pending = []
    def seen = []
    manifest.apps.each { app ->
        if (!(app instanceof String) || seen.contains(app)) {
            throw new Exception('apps must contain unique names')
        }
        seen.add(app)
        def settings = manifest.app_settings?.get(app) ?: [:]
        def requested = settings.containsKey('targets') ? settings.targets : targets
        if (!(requested instanceof List) || requested.isEmpty() ||
                requested.any { !(it instanceof String) || !targets.contains(it) } ||
                requested.toSet().size() != requested.size()) {
            throw new Exception("${app}: targets must be a nonempty list of unique st, mt, jit or mtjit names")
        }
        if (!eligibleNodes[app]) {
            throw new Exception("${app}: no online worker matches its agent label")
        }
        def limits = settings.containsKey('max_parallel_cases') ? settings.max_parallel_cases : [:]
        if (!(limits instanceof Map) || limits.any { target, limit ->
                !requested.contains(target) || !(limit instanceof Number) ||
                limit <= 0 || limit != limit.intValue() }) {
            throw new Exception("${app}: max_parallel_cases must map enabled targets to positive integers")
        }
        targets.findAll { requested.contains(it) }.each { target ->
            pending.add([id: "${target}/${app}".toString(), app: app, target: target,
                         nodes: new ArrayList(eligibleNodes[app]),
                         maxParallelCases: limits[target],
                         fallbackSeconds: (settings.timeout ?: 900) as double])
        }
    }
    return [pending: pending, running: [:], completed: [], workers: [:], estimates: [:]]
}

@NonCPS
boolean hasPendingCase(Map state, String worker) {
    return !state.cancelled && state.pending.any { it.nodes.contains(worker) }
}

@NonCPS
void registerWorker(Map state, String worker, Map resources) {
    int slots = resources.slots as int
    if (slots < 1) throw new Exception('Worker requires at least one slot')
    // Map.putAll is allowed by Jenkins's default sandbox; the LinkedHashMap
    // copy constructor is not. Keep a separate map so later input changes
    // cannot change this worker's duration estimates.
    def estimates = [:]
    estimates.putAll(resources.case_seconds ?: [:])
    state.workers[worker] = [slots: slots, active: 0, estimates: estimates]
    (resources.case_seconds ?: [:]).each { key, seconds ->
        if (seconds instanceof Number && seconds > 0) {
            state.estimates[key] = Math.max((state.estimates[key] ?: 0) as double, seconds as double)
        }
    }
}

@NonCPS
Map claimCase(Map state, String worker) {
    if (state.cancelled) return [status: 'done']
    def capacity = state.workers[worker]
    if (!capacity) throw new Exception('Worker has not been prepared: ' + worker)
    def eligible = state.pending.findAll { it.nodes.contains(worker) }
    if (eligible.isEmpty()) return [status: 'done']
    if (capacity.active >= capacity.slots) throw new Exception('Browser capacity exceeded: ' + worker)
    // Prefer this host's latest measured time, then another host's measurement,
    // then the app's phase budget. Stable IDs break equal-duration ties.
    def estimate = { task -> capacity.estimates[task.id] ?: state.estimates[task.id] ?: task.fallbackSeconds }
    eligible.sort { a, b -> (estimate(b) <=> estimate(a)) ?: (a.id <=> b.id) }
    def task = eligible[0]
    int limit = Math.min(capacity.slots as int, (task.maxParallelCases ?: capacity.slots) as int)
    state.running.each { id, lease ->
        if (lease.worker == worker && lease.maxParallelCases) {
            limit = Math.min(limit, lease.maxParallelCases as int)
        }
    }
    // Drain enough work for a sensitive case, and keep its limit until it exits.
    // Waiting lanes retain their executor reservation and can refill afterward.
    if (capacity.active >= limit) return [status: 'wait']
    state.pending.remove(task)
    state.running[task.id] = [worker: worker, maxParallelCases: task.maxParallelCases]
    capacity.active++
    return [status: 'run', task: task, estimatedSeconds: estimate(task)]
}

@NonCPS
void cancelQueue(Map state) {
    // Keep unclaimed cases visible for the final coverage check and checkpoints.
    state.cancelled = true
}

@NonCPS
void finishCase(Map state, String worker, String id) {
    def running = state.running[id]
    if (!running || running.worker != worker) throw new Exception('Invalid case ownership: ' + id)
    state.running.remove(id)
    state.workers[worker].active--
    state.completed.add(id)
}

return this
