// Self-signed TLS certificate/key for the Configure-mode HTTPS server (spec 6).
//
// AUTO-GENERATED - DO NOT EDIT BY HAND.
// Regenerate with openssl (a single command, wrapped here for readability):
//   openssl req -x509 -newkey rsa:2048 -keyout key.pem -out cert.pem
//       -days 3650 -nodes -subj "/CN=esp32-thermo.local"
//       -addext "subjectAltName=DNS:esp32-thermo.local,IP:172.168.99.1"
//
// This is a DEVELOPMENT certificate; replace before production deployment.
#include "logic/self_signed_cert.hpp"
// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstring>

namespace thermo::logic::certs {

const char kServerCertPem[] =
    "-----BEGIN CERTIFICATE-----\n"
    "MIIDQDCCAiigAwIBAgIUAOaTH5OeNqVb37THzN5GDwlQfgEwDQYJKoZIhvcNAQEL\n"
    "BQAwHTEbMBkGA1UEAwwSZXNwMzItdGhlcm1vLmxvY2FsMB4XDTI2MTIwMzAwMTY0\n"
    "OFoXDTM2MTEzMDAwMTY0OFowHTEbMBkGA1UEAwwSZXNwMzItdGhlcm1vLmxvY2Fs\n"
    "MIIBIjANBgkqhkiG9w0BAQEFAAOCAQ8AMIIBCgKCAQEAloAdwaR0N+/PbfBSTJYL\n"
    "SUAj8nDqklR2kzpgaxSQRs5WW/HXVxsR7hjEsb+ZlOGoVOqdakjAA8ucO8aw3img\n"
    "Bzykw69yhQakj975M6cAeJkJCkdNOBq96X8YlHam7IMvCY+GmIcN13HtSmycScmZ\n"
    "RaIKW0gU4DG02HBE81FJHIAHS1jU0Is2/5JdPLrSrFY3EKa20MrAwGHqf0bl19KQ\n"
    "RuWpW125TjLg6PVC8NknIY8/3UrZ8lPbTQ8RQKCKDqic1r3VvnJLzmq6Nejxo/XV\n"
    "DCu6+xas9Xbo82BSAIUZH3BxAroy+R9J4RjtaGUpVYxydOaJyre4D9mo8tvaRg07\n"
    "CwIDAQABo3gwdjAdBgNVHQ4EFgQUHCDFzhNr1BgcmYoCVCJk0Dbn1sAwHwYDVR0j\n"
    "BBgwFoAUHCDFzhNr1BgcmYoCVCJk0Dbn1sAwDwYDVR0TAQH/BAUwAwEB/zAjBgNV\n"
    "HREEHDAaghJlc3AzMi10aGVybW8ubG9jYWyHBKyoYwEwDQYJKoZIhvcNAQELBQAD\n"
    "ggEBABeLGx66jf3ni/Z4Mvs/LZCvy2nMAxAeUTiemnkXoiVTUDBhplubWzznJo9X\n"
    "LDVrCJPevGvb1dSEseM9vUhc8nNsbHzb0In8BT4JUSvVvCgpkuH6hcQTBB8xOFEJ\n"
    "h3HMAsKxGw6kZguvKzTiHRBTgPlBOJppvylXH40iwEEqTpGLfMqWYzm/iMo3Jm85\n"
    "S5jwFF23GBvsRgCrhNiPtaKUveb5nhSwobtIRYOjvKJ4Xl7UzGoE2spSfZkyX0zH\n"
    "DWh1+e/TFBiN4T1ghyvwp5pLG9CBcNZ96odC4NG/FOmAZyQLM5t/vDnia6AxozH7\n"
    "oO2ZH5ma0sP9V2Tx3lTBLu9PlfE=\n"
    "-----END CERTIFICATE-----\n";

const char kServerKeyPem[] =
    "-----BEGIN PRIVATE KEY-----\n"
    "MIIEvAIBADANBgkqhkiG9w0BAQEFAASCBKYwggSiAgEAAoIBAQCWgB3BpHQ3789t\n"
    "8FJMlgtJQCPycOqSVHaTOmBrFJBGzlZb8ddXGxHuGMSxv5mU4ahU6p1qSMADy5w7\n"
    "xrDeKaAHPKTDr3KFBqSP3vkzpwB4mQkKR004Gr3pfxiUdqbsgy8Jj4aYhw3Xce1K\n"
    "bJxJyZlFogpbSBTgMbTYcETzUUkcgAdLWNTQizb/kl08utKsVjcQprbQysDAYep/\n"
    "RuXX0pBG5albXblOMuDo9ULw2Schjz/dStnyU9tNDxFAoIoOqJzWvdW+ckvOaro1\n"
    "6PGj9dUMK7r7Fqz1dujzYFIAhRkfcHECujL5H0nhGO1oZSlVjHJ05onKt7gP2ajy\n"
    "29pGDTsLAgMBAAECggEAAZTStBtzT5vRu08oZ/7S8IjRfvx599P57IhvqQd8HiiQ\n"
    "iEmQ9ddmXOKzoJspnAKWUQoZYanJ6kPZeq3BnFTe24gqF7Mq9LXeb4/k7vxk89E4\n"
    "Rl/7+VZw0S3fhzBEMb1xISOINQP2tYveg+qCyhvpqzR4KmN7juScJR8pUIegZaVN\n"
    "8eX//oU/oIoMnlOW6j+mIAoPbITs5y+h5xBUHsl96fJSFAHBrYxZ8dJaMVqS7FN+\n"
    "c0ke8Y0Ab1dOTzqmuOhxXXV8QOvFWPq6rdoYERVE32KApC0d54Dq1ANJIcPLB7zw\n"
    "8Hg8Z9Y6i1iSjhJK5v6AEuw9cTY0WuS5P+LeYh8R+QKBgQDEau/eUvPInGPIvHeC\n"
    "+pmiyDWuFJ8rwzfstJmYVIHIrKb8wIdSrteVnTVVYEChH1mrz6jSPHD0v7oc0H7l\n"
    "crfXUSsNmw8AZFJhizJI7yCbPD0pykz5BBBA49RLqDxBhRW5doweG3HuEq6Frv4B\n"
    "hTKA8K5cmlcCOwhZUUMw6+270wKBgQDEJ2qiZxJTmJvhtWjfcNcamvH8zx/MDQ3U\n"
    "D4hJB4nvkbskxN3peRMndbCZA/McJ8R69WaLpKPu9F19oEoPLgXxcmvVOd7Tl9Wu\n"
    "Dzxbzz9xStNGMXoNwvSmWhBRi800OOazzRc5IIYer37JInD5xh9tbLkVdJU/ouO4\n"
    "3HoOXziY6QKBgCtMY4pAAQuVJg4HNdVCxwFyXxr74saz5y0f9sf0wRNqs/j9vBcH\n"
    "AfEyUaJ7cGPUVGEiitWli0T4yt81OvP7oPkvJG2AZAMzGlH0bGZViHuQAO+ob+Vo\n"
    "9uhHEPKIqJfM7agPsP2mESxpI93GYKoXIbX42IcDYvDT8Jg36LbtG2APAoGAAin5\n"
    "KC+A6UEuvw+0R3rENLvu3X4feK3QMD23oC6gG+98pAwz8oZuaqoGt7lubioWJdEd\n"
    "P38ie9lgSqmBB6fXUvGTNPf9eFIdfl0WqmCf740Gxah4EzzKXCd0NKIZMnFKQkOJ\n"
    "9QxhzmbbPDbQDkFcSWXAqPbvSpNudbSg+BWe1zkCgYA7WdY3eHibp9efzO9ez7/x\n"
    "L4XszdOe0A/JBge+bcPGOlCExEcjlu5g5T9RaORSCvCKDqEdA+TewM2+YFUcbUqH\n"
    "AbwYCiBvRbRSH/iXaK/BN3Rlwx5w60mlQo1VenHK+V3GMHcTapc1SfyLKQIMZPoW\n"
    "KrmpyX9+Q/kk7mhDJMPCRQ==\n"
    "-----END PRIVATE KEY-----\n";

[[nodiscard]] std::size_t server_cert_len() noexcept
{
    return std::strlen(kServerCertPem);
}

[[nodiscard]] std::size_t server_key_len() noexcept
{
    return std::strlen(kServerKeyPem);
}

}  // namespace thermo::logic::certs
