#include "dqm_gateway/product/data_product_registry.h"

#include "dqm_gateway/api/route/api_route_registry.h"
#include "dqm_gateway/model/product.h"
#include "dqm_gateway/model/stores/data_store.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <utility>

namespace dqm_gateway {

void DataProductRegistry::add(std::unique_ptr<DataProduct> product) {
    if (!product)
        throw std::invalid_argument("Cannot register a null data product");
    const std::string name(product->name());
    if (name.empty())
        throw std::invalid_argument("Data product name cannot be empty");
    for (const auto &registered : products_) {
        if (registered->name() == name) {
            throw std::invalid_argument("Duplicate data product: " + name);
        }
    }
    products_.push_back(std::move(product));
    std::stable_sort(products_.begin(), products_.end(), [](const auto &left, const auto &right) {
        return left->ingest_priority() < right->ingest_priority();
    });
}

bool DataProductRegistry::ingest(const Product &product) const {
    std::lock_guard lifecycle_lock(lifecycle_mutex_);
    const bool reset = product.schema == "pioneer-dqm-reset-v1";
    if (product.payload && product.content_type == "application/json" &&
        (reset || product.schema == "dqm-histogram-v1" || product.schema == "dqm-waveform-v1" ||
         product.schema == "dqm-hit-series-v1" || product.schema == "dqm-atar-view-v1")) {
        try {
            const auto *begin = reinterpret_cast<const char *>(product.payload->data());
            const auto value = nlohmann::json::parse(begin, begin + product.payload->size());
            const auto epoch = value.value("epoch", std::string{});
            const auto colon = epoch.rfind(':');
            const auto dash = epoch.rfind('-');
            if (colon != std::string::npos && dash != std::string::npos && dash < colon) {
                const auto stamp = epoch.substr(dash + 1, colon - dash - 1),
                           generation = epoch.substr(colon + 1);
                std::size_t a = 0, b = 0;
                const std::pair<std::uint64_t, std::uint64_t> key{std::stoull(stamp, &a),
                                                                  std::stoull(generation, &b)};
                if (a != stamp.size() || b != generation.size())
                    throw std::invalid_argument("Invalid monitoring epoch");
                const auto current = epochs_.find(product.source);
                if (current != epochs_.end() && key < current->second)
                    return true;
                if (current == epochs_.end() || key > current->second) {
                    for (const auto &entry : products_)
                        entry->store().clear();
                    epochs_[product.source] = key;
                }
            } else if (reset)
                throw std::invalid_argument("Reset requires a monitoring epoch");
            if(reset && value.contains("targets")) {
                const auto& targets=value.at("targets");
                if(!targets.is_array() || targets.empty() || targets.size()>4096)throw std::invalid_argument("Invalid reset targets");
                for(const auto& target:targets) {
                    if((target.at("kind")!="histogram" && target.at("kind")!="atar") ||
                       !target.at("name").is_string() || !target.at("generation").is_number_unsigned() || target.at("generation")==0)
                        throw std::invalid_argument("Invalid reset target");
                }
                for(const auto& target:targets) {
                    auto* store=find_store(target.at("kind")=="histogram" ? "histograms":"atar");
                    if(store)store->reset_item(target.at("name").get<std::string>(),target.at("generation").get<std::uint64_t>());
                }
            }
        } catch (const std::exception &e) {
            std::cerr << "[lifecycle] " << e.what() << '\n';
            return false;
        }
        if (reset)
            return true;
    }
    bool accepted = false;
    bool successful = true;
    for (const auto &data_product : products_) {
        if (!data_product->accepts(product))
            continue;
        accepted = true;
        try {
            successful = data_product->ingest(product) && successful;
        } catch (const std::exception &exception) {
            std::cerr << "[product/" << data_product->name() << "] Product " << product.id
                      << " could not be ingested: " << exception.what() << '\n';
            successful = false;
        }
    }
    return accepted && successful;
}

void DataProductRegistry::register_routes(ApiRouteRegistry &routes) const {
    for (const auto &product : products_) {
        product->register_routes(routes);
    }
}

nlohmann::json DataProductRegistry::catalog() const {
    nlohmann::json result{{"protocol", "dqm-gateway-v1"}};
    for (const auto &product : products_) {
        result[product->name()] = product->store().catalog_json();
    }
    return result;
}

DataStore *DataProductRegistry::find_store(const std::string &name) const noexcept {
    for (const auto &product : products_) {
        if (product->store().name() == name)
            return &product->store();
    }
    return nullptr;
}

} // namespace dqm_gateway
