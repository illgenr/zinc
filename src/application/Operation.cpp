#include "application/Operation.hpp"

namespace zinc::application {

void OperationRegistry::add(OperationDescriptor descriptor) {
    operations_.push_back(std::move(descriptor));
}

const OperationDescriptor* OperationRegistry::find(const QString& name) const {
    for (const auto& op : operations_) {
        if (op.name == name) return &op;
    }
    return nullptr;
}

} // namespace zinc::application
