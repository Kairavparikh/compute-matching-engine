#include "cme/trace.hpp"

#include <chrono>
#include <iostream>
#include <sstream>

namespace {

int failures = 0;

#define CHECK(expression)                                                        \
    do {                                                                         \
        if (!(expression)) {                                                     \
            std::cerr << __FILE__ << ':' << __LINE__                             \
                      << " CHECK failed: " #expression "\n";                    \
            ++failures;                                                          \
        }                                                                        \
    } while (false)

void imports_real_trace_shape_without_inventing_fields() {
    std::istringstream nodes(
        "sn,cpu_milli,memory_mib,gpu,model\n"
        "openb-node-0000,64000,262144,2,P100\n"
        "openb-node-0001,128000,786432,8,V100M32\n"
        "openb-node-cpu,32000,65536,0,\n");
    std::istringstream pods(
        "name,cpu_milli,memory_mib,num_gpu,gpu_milli,gpu_spec,qos,"
        "pod_phase,creation_time,deletion_time,scheduled_time\n"
        "pod-a,12000,16384,1,460,,LS,Running,100,160,100\n"
        "pod-b,16000,32768,2,1000,P100|V100M32,BE,Succeeded,110,130,111\n"
        "pod-c,1000,1024,0,0,,BE,Succeeded,120,125,120\n");

    const auto dataset = cme::load_alibaba_gpu_v2023(nodes, pods);
    CHECK(dataset.metadata.source == "Alibaba cluster-trace-gpu-v2023");
    CHECK(dataset.metadata.capacity_unit == "milli_gpu");
    CHECK(!dataset.metadata.has_prices);
    CHECK(!dataset.metadata.has_regions);
    CHECK(dataset.providers.size() == 2);
    CHECK(dataset.providers[0].quantity == 2'000);
    CHECK(dataset.providers[0].price_per_gpu_hour == 0);
    CHECK(dataset.workload.size() == 2);
    CHECK(dataset.workload[0].job.quantity == 460);
    CHECK(dataset.workload[0].job.gpu_type == "*");
    CHECK(dataset.workload[0].job.priority == 3);
    CHECK(dataset.workload[0].arrival == std::chrono::milliseconds(0));
    CHECK(dataset.workload[0].job.duration == std::chrono::seconds(60));
    CHECK(dataset.workload[1].job.quantity == 2'000);
    CHECK(dataset.workload[1].acceptable_gpu_types.size() == 2);
    CHECK(dataset.workload[1].arrival == std::chrono::seconds(10));

    const auto result = cme::ConstraintScheduler(
        dataset.providers,
        cme::SchedulingPolicy::best_fit).run(dataset.workload);
    CHECK(result.metrics.jobs == 2);
    CHECK(result.metrics.scheduled == 2);
}

void rejects_schema_and_value_errors() {
    std::istringstream bad_nodes("sn,gpu\nnode,8\n");
    std::istringstream pods(
        "name,num_gpu,gpu_milli,gpu_spec,qos,creation_time,deletion_time\n");
    try {
        (void)cme::load_alibaba_gpu_v2023(bad_nodes, pods);
        CHECK(false);
    } catch (const std::runtime_error&) {
        CHECK(true);
    }

    std::istringstream nodes(
        "sn,cpu_milli,memory_mib,gpu,model\nnode,1,1,nope,H100\n");
    try {
        (void)cme::load_alibaba_gpu_v2023(nodes, pods);
        CHECK(false);
    } catch (const std::runtime_error&) {
        CHECK(true);
    }
}

}  // namespace

int main() {
    imports_real_trace_shape_without_inventing_fields();
    rejects_schema_and_value_errors();
    if (failures == 0) {
        std::cout << "All trace tests passed\n";
        return 0;
    }
    std::cerr << failures << " trace test(s) failed\n";
    return 1;
}
