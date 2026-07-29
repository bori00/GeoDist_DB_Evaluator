#include <iostream>
#include "TxnCategory.h"

int main(int argc, char* argv[]) {
    TxnCategory category(10.5, 25.0);
    std::cout << "2PL Simulator initialized." << std::endl;
    std::cout << "Read-only locks latency: " << category.read_only_locks_latency_ms << " ms" << std::endl;
    std::cout << "Read-write locks latency: " << category.read_write_locks_latency_ms << " ms" << std::endl;
    return 0;
}
