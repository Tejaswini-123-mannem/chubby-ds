#include "coordination.h"

#include <iostream>

int main() {
    const Command acquire_a{Operation::Acquire, "3", "A", "config"};
    const struct {
        Command command;
        Result expected;
        const char* description;
    } steps[] = {
        {{Operation::Open, "1", "A"}, {Status::Ok, 0, 1}, "A opens at lease revision 1"},
        {{Operation::Open, "2", "B"}, {Status::Ok, 0, 1}, "B opens a session"},
        {acquire_a, {Status::Ok, 1}, "A acquires config with token 1"},
        {acquire_a, {Status::Ok, 1}, "A retries and gets the original token 1"},
        {{Operation::Acquire, "3", "B", "config"}, {Status::RequestIdConflict},
         "A reused request ID with different input is rejected"},
        {{Operation::Acquire, "4", "A", "jobs"}, {Status::Ok, 1},
         "A also acquires jobs, which has its own token counter"},
        {{Operation::Acquire, "5", "B", "config"}, {Status::Busy}, "B finds config busy"},
        {{Operation::Renew, "6", "A"}, {Status::Ok, 0, 2}, "A renews to lease revision 2"},
        {{Operation::Expire, "7", "A", "", 1}, {Status::StaleExpiry},
         "Expiry for revision 1 leaves A active"},
        {{Operation::Acquire, "8", "B", "config"}, {Status::Busy}, "A still owns config"},
        {{Operation::Expire, "9", "A", "", 2}, {Status::Ok}, "Expiry at revision 2 frees A's locks"},
        {{Operation::Acquire, "10", "A", "config"}, {Status::ExpiredSession},
         "Expired A cannot acquire with a fresh request"},
        {{Operation::Acquire, "11", "B", "config"}, {Status::Ok, 2}, "B acquires config with token 2"},
        {{Operation::Acquire, "12", "B", "jobs"}, {Status::Ok, 2}, "B acquires jobs with token 2"},
    };

    Coordination state;
    for (const auto& step : steps) {
        const Result actual = state.Apply(step.command);
        if (actual.status != step.expected.status || actual.token != step.expected.token ||
            actual.lease_revision != step.expected.lease_revision) {
            std::cerr << "Unexpected result: " << step.description << '\n';
            return 1;
        }
        std::cout << step.description << '\n';
    }
}
