#include "lock.h"

#include <iostream>

int main() {
    Lock lock;

    const auto first_token = lock.Acquire("A");
    std::cout << "A acquires: " << first_token.value() << '\n';

    const auto busy_token = lock.Acquire("B");
    std::cout << "B tries to acquire: " << (busy_token ? "granted" : "busy") << '\n';

    const bool released_by_b = lock.Release("B");
    std::cout << "B tries to release: " << (released_by_b ? "released" : "denied") << '\n';

    const bool released_by_a = lock.Release("A");
    std::cout << "A releases: " << (released_by_a ? "released" : "denied") << '\n';

    const auto next_token = lock.Acquire("B");
    std::cout << "B acquires: " << next_token.value() << '\n';
}
