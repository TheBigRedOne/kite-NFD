/* -*- Mode:C++; c-file-style:"gnu"; indent-tabs-mode:nil; -*- */
/*
 * Copyright (c) 2014-2024,  Regents of the University of California,
 *                           Arizona Board of Regents,
 *                           Colorado State University,
 *                           University Pierre & Marie Curie, Sorbonne University,
 *                           Washington University in St. Louis,
 *                           Beijing Institute of Technology,
 *                           The University of Memphis.
 *
 * This file is part of NFD (Named Data Networking Forwarding Daemon).
 * See AUTHORS.md for complete list of NFD authors and contributors.
 *
 * NFD is free software: you can redistribute it and/or modify it under the terms
 * of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * NFD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR
 * PURPOSE.  See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with
 * NFD, e.g., in COPYING.md file.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "fw/forwarder.hpp"

#include "tests/test-common.hpp"
#include "tests/daemon/global-io-fixture.hpp"
#include "tests/daemon/face/dummy-face.hpp"

#include <ndn-cxx/kite/kite-common.hpp>

#include <algorithm>
#include <limits>

namespace nfd::tests {

static Name
makeKiteTraceName(uint64_t seq, const PartialName& producerSuffix = PartialName("/alice"))
{
  Name name("/rv");
  name.append(ndn::kite::KITE_KEYWORD);
  name.append(producerSuffix);
  name.append(name::Component::fromNumber(seq, tlv::SequenceNumNameComponent));
  static const uint8_t digest[32]{};
  name.append(name::Component(tlv::ParametersSha256DigestComponent, digest));
  return name;
}

static shared_ptr<Interest>
makeKiteRequest(uint64_t seq, time::milliseconds lifetime = ndn::DEFAULT_INTEREST_LIFETIME)
{
  return makeInterest(makeKiteTraceName(seq), false, lifetime);
}

static shared_ptr<Data>
makeKiteAck(const Name& name)
{
  auto data = make_shared<Data>(name);
  data->setContentType(tlv::ContentType_KiteAck);
  data->setFreshnessPeriod(0_ms);
  return signData(data);
}

static size_t
countSent(const DummyFace& face, const Name& name)
{
  return std::count_if(face.sentInterests.begin(), face.sentInterests.end(),
                       [&] (const Interest& interest) { return interest.getName() == name; });
}

class KiteIirFixture : public GlobalIoTimeFixture
{
protected:
  template<typename ...Args>
  shared_ptr<DummyFace>
  addFace(Args&&... args)
  {
    auto face = make_shared<DummyFace>(std::forward<Args>(args)...);
    faceTable.add(face);
    return face;
  }

  void
  installRoute(const Name& prefix, Face& face)
  {
    fib::Entry* entry = fib.insert(prefix).first;
    fib.addOrUpdateNextHop(*entry, face, 0);
  }

  void
  forwardPending(DummyFace& consumer, const Interest& interest)
  {
    consumer.receiveInterest(interest);
    this->advanceClocks(10_ms, 50_ms);
  }

  void
  acceptTrace(DummyFace& producer, DummyFace& rv, uint64_t seq)
  {
    auto request = makeKiteRequest(seq);
    producer.receiveInterest(*request);
    this->advanceClocks(10_ms, 50_ms);
    BOOST_REQUIRE(!rv.sentInterests.empty());
    rv.receiveData(*makeKiteAck(rv.sentInterests.back().getName()));
    this->advanceClocks(10_ms, 50_ms);
  }

protected:
  FaceTable faceTable;
  Forwarder forwarder{faceTable};
  Fib& fib{forwarder.getFib()};
  Tib& tib{forwarder.getTib()};
  Pit& pit{forwarder.getPit()};
};

BOOST_AUTO_TEST_SUITE(Fw)
BOOST_FIXTURE_TEST_SUITE(TestKiteIir, KiteIirFixture)

BOOST_AUTO_TEST_CASE(DisabledDoesNotRetransmit)
{
  auto consumer = addFace();
  auto rv = addFace();
  auto producer = addFace();
  installRoute("/rv", *rv);
  installRoute("/rv/alice", *rv);

  auto pending = makeInterest("/rv/alice/file");
  forwardPending(*consumer, *pending);
  BOOST_REQUIRE_EQUAL(countSent(*rv, pending->getName()), 1);

  acceptTrace(*producer, *rv, 1);

  const tib::Entry* entry = tib.findExactMatch("/rv/alice");
  BOOST_REQUIRE(entry != nullptr);
  BOOST_REQUIRE_EQUAL(entry->getNextHops().size(), 1);
  BOOST_CHECK_EQUAL(entry->getNextHops().front().getFace().getId(), producer->getId());
  BOOST_CHECK_EQUAL(countSent(*producer, pending->getName()), 0);
}

BOOST_AUTO_TEST_CASE(EnabledRetransmitsEligibleInterest)
{
  forwarder.m_config.kiteIir = true;

  auto consumer = addFace();
  auto rv = addFace();
  auto producer = addFace();
  installRoute("/rv", *rv);
  installRoute("/rv/alice", *rv);

  auto pending = makeInterest("/rv/alice/file");
  forwardPending(*consumer, *pending);
  BOOST_REQUIRE_EQUAL(countSent(*rv, pending->getName()), 1);

  acceptTrace(*producer, *rv, 1);

  BOOST_CHECK_EQUAL(countSent(*producer, pending->getName()), 1);
}

BOOST_AUTO_TEST_CASE(ExpiredInterestIsNotRetransmitted)
{
  forwarder.m_config.kiteIir = true;

  auto consumer = addFace();
  auto rv = addFace();
  auto producer = addFace();
  installRoute("/rv", *rv);

  auto pending = makeInterest("/rv/alice/file", false, 50_ms);
  auto pitEntry = pit.insert(*pending).first;
  pitEntry->insertOrUpdateInRecord(*consumer, *pending);
  this->advanceClocks(10_ms, 80_ms);
  BOOST_REQUIRE(pit.find(*pending) != nullptr);
  BOOST_REQUIRE(pitEntry->hasInRecords());

  acceptTrace(*producer, *rv, 1);

  BOOST_CHECK_EQUAL(countSent(*producer, pending->getName()), 0);
}

BOOST_AUTO_TEST_CASE(ExcludePitAlreadyUsingTraceFace)
{
  forwarder.m_config.kiteIir = true;

  auto consumer = addFace();
  auto rv = addFace();
  auto producer = addFace();
  installRoute("/rv", *rv);
  installRoute("/rv/alice", *producer);

  auto pending = makeInterest("/rv/alice/file");
  forwardPending(*consumer, *pending);
  BOOST_REQUIRE_EQUAL(countSent(*producer, pending->getName()), 1);

  acceptTrace(*producer, *rv, 1);

  BOOST_CHECK_EQUAL(countSent(*producer, pending->getName()), 1);
}

BOOST_AUTO_TEST_CASE(StaleSequenceDoesNotTriggerIir)
{
  forwarder.m_config.kiteIir = true;

  auto consumer = addFace();
  auto rv = addFace();
  auto producer = addFace();
  installRoute("/rv", *rv);
  installRoute("/rv/alice", *rv);

  auto pending = makeInterest("/rv/alice/file");
  forwardPending(*consumer, *pending);

  acceptTrace(*producer, *rv, 2);
  BOOST_REQUIRE_EQUAL(countSent(*producer, pending->getName()), 1);

  acceptTrace(*producer, *rv, 2);
  BOOST_CHECK_EQUAL(countSent(*producer, pending->getName()), 1);

  acceptTrace(*producer, *rv, 1);
  BOOST_CHECK_EQUAL(countSent(*producer, pending->getName()), 1);
}

BOOST_AUTO_TEST_CASE(RespectsPullLimitAndStagger)
{
  forwarder.m_config.kiteIir = true;
  forwarder.m_config.kiteIirMaxPull = 2;

  auto consumer = addFace();
  auto rv = addFace();
  auto producer = addFace();
  installRoute("/rv", *rv);
  installRoute("/rv/alice", *rv);

  auto pending1 = makeInterest("/rv/alice/a");
  auto pending2 = makeInterest("/rv/alice/b");
  auto pending3 = makeInterest("/rv/alice/c");
  forwardPending(*consumer, *pending1);
  forwardPending(*consumer, *pending2);
  forwardPending(*consumer, *pending3);

  auto request = makeKiteRequest(1);
  producer->receiveInterest(*request);
  this->advanceClocks(10_ms, 50_ms);
  rv->receiveData(*makeKiteAck(rv->sentInterests.back().getName()));

  this->advanceClocks(1_ns, 1_ns);
  size_t pulledAfterImmediate = countSent(*producer, pending1->getName()) +
                                countSent(*producer, pending2->getName()) +
                                countSent(*producer, pending3->getName());
  BOOST_CHECK_LE(pulledAfterImmediate, 1);

  this->advanceClocks(1_ms, 1_ms);
  size_t pulledAfterOneMs = countSent(*producer, pending1->getName()) +
                            countSent(*producer, pending2->getName()) +
                            countSent(*producer, pending3->getName());
  BOOST_CHECK_LE(pulledAfterOneMs, 2);
  BOOST_CHECK_GE(pulledAfterOneMs, pulledAfterImmediate);

  this->advanceClocks(10_ms, 50_ms);
  size_t pulledFinal = countSent(*producer, pending1->getName()) +
                       countSent(*producer, pending2->getName()) +
                       countSent(*producer, pending3->getName());
  BOOST_CHECK_EQUAL(pulledFinal, 2);
}

BOOST_AUTO_TEST_CASE(NoUnsafeSendAfterPitOrFaceCleanup)
{
  forwarder.m_config.kiteIir = true;

  auto consumer = addFace();
  auto rv = addFace();
  auto producer = addFace();
  installRoute("/rv", *rv);
  installRoute("/rv/alice", *rv);

  auto pending = makeInterest("/rv/alice/file");
  forwardPending(*consumer, *pending);

  auto request = makeKiteRequest(1);
  producer->receiveInterest(*request);
  this->advanceClocks(10_ms, 50_ms);
  rv->receiveData(*makeKiteAck(rv->sentInterests.back().getName()));

  auto pitEntry = pit.find(*pending);
  BOOST_REQUIRE(pitEntry != nullptr);
  pit.erase(pitEntry.get());
  producer->close();

  BOOST_CHECK_NO_THROW(this->advanceClocks(10_ms, 50_ms));
  BOOST_CHECK_EQUAL(countSent(*producer, pending->getName()), 0);
}

BOOST_AUTO_TEST_CASE(ProcessConfig)
{
  ConfigFile cf;
  forwarder.setConfigFile(cf);

  BOOST_TEST(forwarder.m_config.kiteIir == false);
  BOOST_TEST(forwarder.m_config.kiteIirMaxPull == std::numeric_limits<int32_t>::max());

  std::string config = R"CONFIG(
    forwarder
    {
      kite_iir yes
      kite_iir_max_pull 2
    }
  )CONFIG";

  cf.parse(config, true, "dummy-config");
  BOOST_TEST(forwarder.m_config.kiteIir == false);

  cf.parse(config, false, "dummy-config");
  BOOST_TEST(forwarder.m_config.kiteIir == true);
  BOOST_TEST(forwarder.m_config.kiteIirMaxPull == 2);

  config = R"CONFIG(
    forwarder
    {
    }
  )CONFIG";
  cf.parse(config, false, "dummy-config");
  BOOST_TEST(forwarder.m_config.kiteIir == false);
  BOOST_TEST(forwarder.m_config.kiteIirMaxPull == std::numeric_limits<int32_t>::max());
}

BOOST_AUTO_TEST_SUITE_END() // TestKiteIir
BOOST_AUTO_TEST_SUITE_END() // Fw

} // namespace nfd::tests
