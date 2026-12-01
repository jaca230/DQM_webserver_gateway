#pragma once
#include "dqm_gateway/api/route/api_route.h"
#include <string>
#include <vector>
namespace dqm_gateway {
class ControlRoute final : public ApiRoute {
public:
    ControlRoute(std::string upstream, std::vector<std::string> origins);
    void register_route(ApiContext& context) override;
private:
    std::string upstream_, password_;
    std::vector<std::string> origins_;
};
}
