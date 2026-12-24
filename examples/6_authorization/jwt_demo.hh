#pragma once
/** @file jwt_demo.hh
 * Small, deliberately narrow verifier for the tokens issued by client.py.
 * Only RS256, a local RSA public key and a fixed issuer/audience are accepted.
 * This is not a general JOSE implementation.
 */
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rsa.h>
#include <json/json.h>
#include <algorithm>
#include <ctime>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>

namespace demo {
/// Convert unpadded base64url to bytes with OpenSSL. Input length is bounded by the caller.
inline std::string bytes(std::string s) {
    if (s.empty() || s.size()%4 == 1 ||
        s.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_") != std::string::npos)
        throw std::invalid_argument("base64url");
    std::replace(s.begin(),s.end(),'-','+');
    std::replace(s.begin(),s.end(),'_','/');
    const size_t pad = (4-s.size()%4)%4;
    s.append(pad,'=');
    std::string out(s.size(),0);
    int n = EVP_DecodeBlock(reinterpret_cast<unsigned char*>(&out[0]),
                            reinterpret_cast<const unsigned char*>(s.data()),s.size());
    if (n < static_cast<int>(pad)) throw std::invalid_argument("base64url");
    out.resize(n-pad);
    return out;
}

/// Parse a single JSON object using strict syntax and unique member names.
inline Json::Value object(const std::string& text) {
    Json::CharReaderBuilder builder;
    Json::CharReaderBuilder::strictMode(&builder.settings_);
    builder["stackLimit"] = 16;
    builder["rejectDupKeys"] = true;
    builder["failIfExtra"] = true;
    std::unique_ptr<Json::CharReader> reader(builder.newCharReader());
    Json::Value value;
    std::string errors;
    if (!reader->parse(text.data(),text.data()+text.size(),&value,&errors) || !value.isObject())
        throw std::invalid_argument("JSON object");
    return value;
}

/// First callback. Verify the signed bytes before trusting any payload claims.
inline int decode_auth_bearer_token(const std::string& token, std::string& publicPem,
                                    std::string& decoded) {
    try {
        if (token.size()>8192) return 1;
        const auto a=token.find('.');
        if (a==std::string::npos) return 1;
        const auto b=token.find('.',a+1);
        if (b==std::string::npos || token.find('.',b+1)!=std::string::npos) return 1;
        const auto header=object(bytes(token.substr(0,a)));
        if (header.size()!=2 || header["alg"]!="RS256" || header["typ"]!="JWT") return 1;
        const auto signature=bytes(token.substr(b+1));
        std::unique_ptr<BIO,decltype(&BIO_free)> bio(
            BIO_new_mem_buf(publicPem.data(),static_cast<int>(publicPem.size())),BIO_free);
        if (!bio) return 1;
        std::unique_ptr<EVP_PKEY,decltype(&EVP_PKEY_free)> key(
            PEM_read_bio_PUBKEY(bio.get(),nullptr,nullptr,nullptr),EVP_PKEY_free);
        std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(),EVP_MD_CTX_free);
        EVP_PKEY_CTX* rsa=nullptr;
        if (!key || !ctx || EVP_PKEY_base_id(key.get())!=EVP_PKEY_RSA ||
            EVP_PKEY_bits(key.get())<2048 ||
            EVP_DigestVerifyInit(ctx.get(),&rsa,EVP_sha256(),nullptr,key.get())!=1 ||
            EVP_PKEY_CTX_set_rsa_padding(rsa,RSA_PKCS1_PADDING)!=1 ||
            EVP_DigestVerify(ctx.get(),reinterpret_cast<const unsigned char*>(signature.data()),
                 signature.size(),reinterpret_cast<const unsigned char*>(token.data()),b)!=1) return 1;

        const auto claims=object(bytes(token.substr(a+1,b-a-1)));
        const auto now=std::time(nullptr);
        if (now<0 || claims["iss"]!="navajo-demo" || claims["aud"]!="example-6" ||
            !claims["sub"].isString() || claims["sub"].asString().empty() ||
            !claims["scope"].isString() || !claims["exp"].isInt64() ||
            !claims["iat"].isInt64() || claims["iat"].asInt64()>now ||
            (claims.isMember("nbf") && (!claims["nbf"].isInt64() || claims["nbf"].asInt64()>now)))
            return 1;
        const auto expiry=claims["exp"].asInt64();
        if (expiry<=0 || expiry>now+300 || claims["iat"].asInt64()>=expiry) return 1;
        // Only the two values needed by the remaining callbacks leave this function.
        decoded=std::to_string(expiry)+" "+claims["scope"].asString();
        return 0;
    } catch (...) { return 1; }
}

/// Second callback. libNavajo compares this NumericDate with the current time.
inline time_t get_expiration(std::string& decoded) {
    std::istringstream input(decoded);
    time_t expiry=0;
    return (input >> expiry) ? expiry : 0;
}

/// Third callback. Match complete, space-separated scopes. Unknown resources are denied.
inline int scopes_check(const std::string& decoded, const std::string& resource,
                        std::string& error) {
    const std::string required = resource=="api/profile" ? "profile:read" :
                                 resource=="api/admin" ? "admin:read" : "";
    if (required.empty()) { error="Unknown resource"; return 1; }
    std::istringstream input(decoded);
    std::string word;
    std::getline(input,word,' ');
    while (std::getline(input,word,' ')) if (word==required) return 0;
    error="Required scope: "+required;
    return 1;
}
}
