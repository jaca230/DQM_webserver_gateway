#include "dqm_gateway/product/atar/atar_store.h"
#include <cstring>

#include <catch2/catch_test_macros.hpp>

TEST_CASE("ATAR store returns only the requested view") {
    dqm_gateway::AtarStore store(4096);
    store.update({
        {"schema", "dqm-atar-view-v1"},
        {"view", "occupancy"},
        {"epoch", "run-1"},
        {"sequence", 7},
        {"generated-at-unix-ns", 123},
        {"geometry", {{"channels", 256}, {"layers", 8}, {"strips-per-layer", 32}}},
        {"data", {{"counts", {1, 2, 3}}}},
    });
    store.update({{"schema", "dqm-atar-view-v1"},
                  {"view", "hits-per-event"},
                  {"epoch", "run-1"},
                  {"sequence", 9},
                  {"data", {{"counts", {4, 5}}}}});

    const auto view = store.view("occupancy");
    REQUIRE(view.at("view") == "occupancy");
    REQUIRE(view.at("sequence") == 7);
    REQUIRE(view.at("data").at("counts") == nlohmann::json({1, 2, 3}));
    REQUIRE_FALSE(view.contains("hits-per-event"));
    CHECK(store.view("hits-per-event").at("sequence") == 9);
    CHECK(store.stored_items() == 2);
    CHECK(store.view("not-a-view").empty());
}

#include "dqm_gateway/config/sections/limit_config.h"
#include "dqm_gateway/config/sections/store_config.h"
#include "dqm_gateway/model/product.h"
#include "dqm_gateway/product/atar/atar_product.h"
#include "dqm_gateway/product/data_product_factory_registry.h"
#include "dqm_gateway/product/data_product_registry.h"

TEST_CASE("Monitoring resets clear views and reject stale generation snapshots") {
    dqm_gateway::StoreConfig stores;
    dqm_gateway::LimitConfig limits;
    dqm_gateway::DataProductRegistry registry;
    registry.add(std::make_unique<dqm_gateway::AtarProduct>(
        dqm_gateway::DataProductDependencies{stores, limits, {}}));
    auto product = [](nlohmann::json data) {
        dqm_gateway::Product result;
        result.source = "publisher";
        result.schema = data.at("schema");
        result.content_type = "application/json";
        const auto text = data.dump();
        auto payload = std::make_shared<std::vector<std::byte>>(text.size());
        std::memcpy(payload->data(), text.data(), text.size());
        result.payload = payload;
        return result;
    };
    auto snapshot = [&](const char *epoch, int count) {
        return product({{"schema", "dqm-atar-view-v1"},
                        {"epoch", epoch},
                        {"view", "occupancy"},
                        {"data", {{"counts", {count}}}}});
    };
    auto *store = dynamic_cast<dqm_gateway::AtarStore *>(registry.find_store("atar"));
    REQUIRE(store);
    REQUIRE(registry.ingest(snapshot("7-100:0", 10)));
    CHECK(store->stored_items() == 1);
    REQUIRE(registry.ingest(product({{"schema", "pioneer-dqm-reset-v1"}, {"epoch", "7-100:1"}})));
    CHECK(store->stored_items() == 0);
    REQUIRE(registry.ingest(snapshot("7-100:1", 2)));
    REQUIRE(registry.ingest(snapshot("7-100:0", 99)));
    CHECK(store->view("occupancy")["data"]["counts"][0] == 2);
    // A newer generation is self-describing even if its reset marker was missed.
    REQUIRE(registry.ingest(snapshot("7-100:2", 3)));
    CHECK(store->view("occupancy")["data"]["counts"][0] == 3);
    REQUIRE(registry.ingest(product({{"schema", "dqm-atar-view-v1"},
                                     {"epoch", "7-100:2"},
                                     {"view", "noise"},
                                     {"data", {{"recent", {9}}}}})));
    REQUIRE(registry.ingest(product(
        {{"schema", "pioneer-dqm-reset-v1"},
         {"epoch", "7-100:2"},
         {"targets", nlohmann::json::array(
                         {{{"kind", "atar"}, {"name", "occupancy"}, {"generation", 1}}})}})));
    CHECK(store->view("occupancy").empty());
    CHECK_FALSE(store->view("noise").empty());
    REQUIRE(registry.ingest(snapshot("7-100:2", 99)));
    CHECK(store->view("occupancy").empty());
    REQUIRE(registry.ingest(product({{"schema", "dqm-atar-view-v1"},
                                     {"epoch", "7-100:2"},
                                     {"view", "occupancy"},
                                     {"reset-generation", 1},
                                     {"data", {{"counts", {1}}}}})));
    CHECK(store->view("occupancy")["data"]["counts"][0] == 1);
    CHECK_FALSE(store->view("noise").empty());
}
