#include <cstdio>
#include <cstdlib>
#include <string>

#include "tapo_cipher.h"
#include "tapo_client.h"
#include "tapo_transport_posix.h"

using namespace esphome::tapo;

static int failures = 0;

#define CHECK(cond)                                     \
  do {                                                  \
    if (!(cond)) {                                      \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
      failures++;                                       \
    }                                                   \
  } while (0)

static void test_cipher_roundtrip() {
  std::vector<uint8_t> ls = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  std::vector<uint8_t> rs = {17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32};
  std::vector<uint8_t> ah = {33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48};

  TapoCipher cipher(ls, rs, ah);

  std::string plaintext = "Hello, World! KLAP v2";
  auto enc1 = cipher.encrypt(plaintext);
  CHECK(enc1.body.size() >= 32);
  CHECK(enc1.body.size() % 16 == 0);

  std::string dec1;
  CHECK(cipher.decrypt(enc1.seq, enc1.body, dec1));
  CHECK(dec1 == plaintext);

  // Seq must strictly increase.
  auto enc2 = cipher.encrypt("x");
  CHECK(enc2.seq == enc1.seq + 1);

  // Different plaintext should produce different ciphertext.
  CHECK(enc2.body != enc1.body);
}

static void test_client_against_mock(const std::string &host, int port, const std::string &user,
                                     const std::string &pass) {
  PosixTransport transport(host, port);
  TapoClient client;
  client.set_transport(&transport);

  CHECK(client.handshake(user, pass));

  // get_device_info
  std::string info = client.send_message("{\"method\":\"get_device_info\",\"params\":{}}");
  CHECK(!info.empty());
  CHECK(info.find("\"error_code\":0") != std::string::npos);

  // set on + brightness 42
  std::string set = client.send_message(
      "{\"method\":\"set_device_info\",\"params\":{\"device_on\":true,\"brightness\":42}}");
  CHECK(!set.empty());
  CHECK(set.find("\"error_code\":0") != std::string::npos);

  info = client.send_message("{\"method\":\"get_device_info\",\"params\":{}}");
  CHECK(info.find("\"device_on\":true") != std::string::npos);
  CHECK(info.find("\"brightness\":42") != std::string::npos);

  // turn off
  set = client.send_message("{\"method\":\"set_device_info\",\"params\":{\"device_on\":false}}");
  CHECK(!set.empty());
  CHECK(set.find("\"error_code\":0") != std::string::npos);
  info = client.send_message("{\"method\":\"get_device_info\",\"params\":{}}");
  CHECK(info.find("\"device_on\":false") != std::string::npos);

  // Color RGB: hue + saturation, color_temp reseteado a 0.
  set = client.send_message(
      "{\"method\":\"set_device_info\",\"params\":{\"device_on\":true,\"brightness\":80,"
      "\"hue\":200,\"saturation\":80,\"color_temp\":0}}");
  CHECK(!set.empty());
  CHECK(set.find("\"error_code\":0") != std::string::npos);
  info = client.send_message("{\"method\":\"get_device_info\",\"params\":{}}");
  CHECK(info.find("\"hue\":200") != std::string::npos);
  CHECK(info.find("\"saturation\":80") != std::string::npos);

  // Temperatura de color: color_temp en kelvin, hue/saturation a 0.
  set = client.send_message(
      "{\"method\":\"set_device_info\",\"params\":{\"device_on\":true,\"brightness\":80,"
      "\"color_temp\":4000,\"hue\":0,\"saturation\":0}}");
  CHECK(!set.empty());
  CHECK(set.find("\"error_code\":0") != std::string::npos);
  info = client.send_message("{\"method\":\"get_device_info\",\"params\":{}}");
  CHECK(info.find("\"color_temp\":4000") != std::string::npos);

  // Negative test: wrong password must fail handshake1.
  TapoClient bad;
  bad.set_transport(&transport);
  CHECK(!bad.handshake(user, "wrongpassword"));
  printf("  [negative] handshake fails as expected: %s\n", bad.get_error_message().c_str());
}

static void test_plug_against_mock(const std::string &host, int port, const std::string &user,
                                   const std::string &pass) {
  PosixTransport transport(host, port);
  TapoClient client;
  client.set_transport(&transport);

  CHECK(client.handshake(user, pass));

  // A plug exposes no light fields (brightness/hue/saturation/color_temp).
  std::string info = client.send_message("{\"method\":\"get_device_info\",\"params\":{}}");
  CHECK(!info.empty());
  CHECK(info.find("\"error_code\":0") != std::string::npos);
  CHECK(info.find("\"brightness\"") == std::string::npos);

  // Plain on/off, no light fields.
  std::string set = client.send_message("{\"method\":\"set_device_info\",\"params\":{\"device_on\":true}}");
  CHECK(!set.empty());
  CHECK(set.find("\"error_code\":0") != std::string::npos);
  info = client.send_message("{\"method\":\"get_device_info\",\"params\":{}}");
  CHECK(info.find("\"device_on\":true") != std::string::npos);

  set = client.send_message("{\"method\":\"set_device_info\",\"params\":{\"device_on\":false}}");
  CHECK(!set.empty());
  CHECK(set.find("\"error_code\":0") != std::string::npos);
  info = client.send_message("{\"method\":\"get_device_info\",\"params\":{}}");
  CHECK(info.find("\"device_on\":false") != std::string::npos);
}

int main(int argc, char **argv) {
  printf("== test_cipher_roundtrip ==\n");
  test_cipher_roundtrip();

  if (argc < 6) {
    printf("usage: %s HOST LIGHT_PORT PLUG_PORT USER PASS\n", argv[0]);
    return failures ? 1 : 0;
  }
  std::string host = argv[1];
  int light_port = std::atoi(argv[2]);
  int plug_port = std::atoi(argv[3]);
  std::string user = argv[4];
  std::string pass = argv[5];

  printf("== test_client_against_mock (light %s:%d) ==\n", host.c_str(), light_port);
  test_client_against_mock(host, light_port, user, pass);

  printf("== test_plug_against_mock (plug %s:%d) ==\n", host.c_str(), plug_port);
  test_plug_against_mock(host, plug_port, user, pass);

  if (failures == 0) {
    printf("ALL TESTS PASSED\n");
    return 0;
  }
  printf("%d FAILURES\n", failures);
  return 1;
}
