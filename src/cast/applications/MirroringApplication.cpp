#include "cast/applications/MirroringApplication.hpp"

namespace titans::cast {

bool MirroringApplication::supportsOffer(const CastMessage& message) const noexcept {
    return message.namespaceName == kNamespace &&
           message.payloadType == PayloadType::String &&
           message.jsonPayload().contains("type");
}

util::Json MirroringApplication::createAnswer(const util::Json& offer) const {
    util::Json answer = util::Json::object();
    answer["type"] = "ANSWER";
    answer["result"] = "success";
    answer["videoCodec"] = "h264";
    answer["audioCodec"] = "opus";
    answer["maxWidth"] = 1920;
    answer["maxHeight"] = 1080;
    answer["appId"] = kAppId;
    (void)offer;
    return answer;
}

} // namespace titans::cast
