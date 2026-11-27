#include "dqm_gateway/product/atar/atar_store.h"

#include <cstdint>
#include <mutex>
#include <stdexcept>
#include <utility>

namespace dqm_gateway {
void AtarStore::clear() { std::unique_lock lock(mutex_); views_.clear(); generations_.clear(); bytes_=0; }

AtarStore::AtarStore(std::size_t maximum_bytes) : maximum_bytes_(maximum_bytes) {
    if (maximum_bytes == 0) throw std::invalid_argument("ATAR store limit must be positive");
}
void AtarStore::update(nlohmann::json product) {
    const auto view = product.value("view", "");
    if (view.empty()) throw std::invalid_argument("ATAR view product has no view");
    const auto bytes = product.dump().size();
    if (bytes > maximum_bytes_) throw std::length_error("ATAR product exceeds store limit");
    std::unique_lock lock(mutex_);
    const auto generation=product.value("reset-generation",std::uint64_t{0});
    const auto floor=generations_.find(view);
    if(floor!=generations_.end() && generation<floor->second)return;
    const auto existing = views_.find(view);
    if(existing!=views_.end() && existing->second.value("epoch","")==product.value("epoch","") &&
       existing->second.value("reset-generation",std::uint64_t{0})==generation &&
       existing->second.value("sequence",std::uint64_t{0})>product.value("sequence",std::uint64_t{0}))return;
    const auto replaced_bytes = existing == views_.end() ? 0 : existing->second.dump().size();
    if (bytes_ - replaced_bytes + bytes > maximum_bytes_)
        throw std::length_error("ATAR views exceed store limit");
    bytes_ = bytes_ - replaced_bytes + bytes;
    generations_[view]=generation;
    views_[view] = std::move(product);
}
nlohmann::json AtarStore::view(const std::string& name) const {
    std::shared_lock lock(mutex_);
    const auto found = views_.find(name);
    return found == views_.end() ? nlohmann::json::object() : found->second;
}
nlohmann::json AtarStore::catalog_json() const {
    std::shared_lock lock(mutex_);
    auto products = nlohmann::json::array();
    for (const auto& [name, product] : views_)
        products.push_back({{"view", name},
            {"sequence", product.value("sequence", std::uint64_t{0})}});
    return {{"available", !views_.empty()}, {"schema", "dqm-atar-view-v1"},
        {"views", std::move(products)}};
}
std::size_t AtarStore::stored_items() const { std::shared_lock lock(mutex_); return views_.size(); }
std::size_t AtarStore::stored_bytes() const { std::shared_lock lock(mutex_); return bytes_; }
}  // namespace dqm_gateway

namespace dqm_gateway {
void AtarStore::reset_item(const std::string& name,std::uint64_t generation) {
    std::unique_lock lock(mutex_);
    const auto previous=generations_.find(name);
    if(previous!=generations_.end() && previous->second>=generation)return;
    if(previous==generations_.end() && generations_.size()>=128)throw std::length_error("ATAR reset target limit reached");
    const auto found=views_.find(name);
    if(found!=views_.end()){bytes_-=found->second.dump().size();views_.erase(found);}
    generations_[name]=generation;
}
}
