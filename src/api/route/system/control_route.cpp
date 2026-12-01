#include "dqm_gateway/api/route/system/control_route.h"
#include "dqm_gateway/api/context/api_context.h"
#include <drogon/drogon.h>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cstdlib>
#include <stdexcept>
#include <regex>
namespace dqm_gateway {
namespace {
bool equal_secret(const std::string& a, const std::string& b) {
    unsigned diff = a.size() ^ b.size();
    for (std::size_t i=0; i<b.size(); ++i) diff |= (i<a.size()?static_cast<unsigned char>(a[i]):0) ^ static_cast<unsigned char>(b[i]);
    return diff==0;
}
}
ControlRoute::ControlRoute(std::string upstream, std::vector<std::string> origins)
 : upstream_(std::move(upstream)), origins_(std::move(origins)) {
    const auto* configured=std::getenv("PIONEER_DQM_CONTROL_PASSWORD");
    password_=configured?configured:"pioneer";
    if(password_.empty()) throw std::invalid_argument("DQM control password cannot be empty");
    std::smatch address;
    if(!std::regex_match(upstream_,address,std::regex(R"(^http://(127\.0\.0\.1|localhost):([0-9]{1,5})/?$)")) ||
       std::stoi(address[2].str())<1 || std::stoi(address[2].str())>65535)
        throw std::invalid_argument("Publisher control URL must use loopback HTTP and a valid port");
    const auto port=address[2].str();
    upstream_="http://127.0.0.1:"+port; // The publisher intentionally listens on IPv4 loopback.
}
void ControlRoute::register_route(ApiContext& context) {
    for(const std::string endpoint : {"status","targets","catalog","settings","reset","plot"}) {
        const bool read=endpoint=="status" || endpoint=="targets";
        const bool mutation=!read && endpoint!="catalog";
        drogon::app().registerHandler("/api/v1/control/"+endpoint,
          [this,&context,endpoint,read,mutation](const drogon::HttpRequestPtr& request, ApiContext::Callback&& callback) {
            const auto origin=request->getHeader("origin");
            if(!origin.empty() && std::find(origins_.begin(),origins_.end(),origin)==origins_.end()) {
                context.send_error(callback,403,"Control origin is not allowed"); return;
            }
            if(request->method()==drogon::Options) {
                auto response=drogon::HttpResponse::newHttpResponse();
                response->setStatusCode(drogon::k204NoContent);
                response->addHeader("Access-Control-Allow-Methods",read?"GET, OPTIONS":"POST, OPTIONS");
                response->addHeader("Access-Control-Allow-Headers","Content-Type, X-DQM-Password, X-DQM-Confirmed");
                response->addHeader("Cache-Control","no-store"); callback(response); return;
            }
            if(!context.allow(request,callback)) return;
            if(mutation && !equal_secret(request->getHeader("x-dqm-password"),password_)) {
                context.send_error(callback,403,"Incorrect control password"); return;
            }
            if(mutation && request->getHeader("x-dqm-confirmed")!="true") {
                context.send_error(callback,400,"Confirm that this change affects other clients"); return;
            }
            if(request->body().size()>1048576) {context.send_error(callback,413,"Control request is too large");return;}
            auto upstream=drogon::HttpRequest::newHttpRequest();
            upstream->setMethod(read?drogon::Get:drogon::Post);
            upstream->setPath("/api/"+endpoint);
            upstream->setContentTypeCode(drogon::CT_APPLICATION_JSON);
            upstream->setBody(std::string(request->body()));
            if(mutation) {
                upstream->addHeader("X-DQM-Password",request->getHeader("x-dqm-password"));
                upstream->addHeader("X-DQM-Confirmed","true");
            }
            auto client=drogon::HttpClient::newHttpClient(upstream_);
            client->sendRequest(upstream,[client,callback=std::move(callback)](drogon::ReqResult result,const drogon::HttpResponsePtr& response) mutable {
                if(result!=drogon::ReqResult::Ok || !response) {
                    auto failure=drogon::HttpResponse::newHttpResponse(); failure->setStatusCode(drogon::k502BadGateway);
                    failure->setContentTypeCode(drogon::CT_APPLICATION_JSON);failure->setBody(R"({"error":"Publisher controls are unavailable"})");
                    failure->addHeader("Cache-Control","no-store");callback(failure);return;
                }
                auto forwarded=drogon::HttpResponse::newHttpResponse();forwarded->setStatusCode(response->statusCode());
                forwarded->setContentTypeCode(drogon::CT_APPLICATION_JSON);forwarded->setBody(std::string(response->body()));
                forwarded->addHeader("Cache-Control","no-store");callback(forwarded);
            },3.0);
          },{read?drogon::Get:drogon::Post,drogon::Options});
    }
}
}
