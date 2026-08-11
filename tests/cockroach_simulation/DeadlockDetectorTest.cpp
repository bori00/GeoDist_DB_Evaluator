#include <gtest/gtest.h>
#include "../../cockroach_simulation/DeadlockDetector.h"
#include "../../cockroach_simulation/Transaction.h"

class DeadlockDetectorTest : public ::testing::Test {
protected:
    DeadlockDetector detector{42};
};

TEST_F(DeadlockDetectorTest, AddEdgeNoCycle) {
    TxnCategory cat;
    auto t1 = std::make_shared<Transaction>(1, cat);
    auto t2 = std::make_shared<Transaction>(2, cat);

    auto result = detector.AddEdge(t1, t2);
    EXPECT_TRUE(result.empty());
    EXPECT_TRUE(detector.HasEdge(t1, t2));
    EXPECT_EQ(detector.EdgeCount(), 1u);
}

TEST_F(DeadlockDetectorTest, AddEdgeTwoNodeCycle) {
    TxnCategory cat;
    auto t1 = std::make_shared<Transaction>(1, cat);
    auto t2 = std::make_shared<Transaction>(2, cat);

    EXPECT_TRUE(detector.AddEdge(t1, t2).empty());
    
    // t2 -> t1 creates cycle t1 -> t2 -> t1
    auto aborts = detector.AddEdge(t2, t1);
    ASSERT_EQ(aborts.size(), 1u);
    EXPECT_TRUE(aborts[0] == t1 || aborts[0] == t2);

    // Victim node should be removed from graph
    EXPECT_FALSE(detector.HasNode(aborts[0]));
}

TEST_F(DeadlockDetectorTest, AddEdgeThreeNodeCycle) {
    TxnCategory cat;
    auto t1 = std::make_shared<Transaction>(1, cat);
    auto t2 = std::make_shared<Transaction>(2, cat);
    auto t3 = std::make_shared<Transaction>(3, cat);

    EXPECT_TRUE(detector.AddEdge(t1, t2).empty());
    EXPECT_TRUE(detector.AddEdge(t2, t3).empty());

    // t3 -> t1 creates cycle t1 -> t2 -> t3 -> t1
    auto aborts = detector.AddEdge(t3, t1);
    ASSERT_EQ(aborts.size(), 1u);
    EXPECT_TRUE(aborts[0] == t1 || aborts[0] == t2 || aborts[0] == t3);
    EXPECT_FALSE(detector.HasNode(aborts[0]));
}

TEST_F(DeadlockDetectorTest, RemoveNode) {
    TxnCategory cat;
    auto t1 = std::make_shared<Transaction>(1, cat);
    auto t2 = std::make_shared<Transaction>(2, cat);
    auto t3 = std::make_shared<Transaction>(3, cat);

    detector.AddEdge(t1, t2);
    detector.AddEdge(t2, t3);

    detector.RemoveNode(t2);

    EXPECT_FALSE(detector.HasNode(t2));
    EXPECT_FALSE(detector.HasEdge(t1, t2));
    EXPECT_FALSE(detector.HasEdge(t2, t3));
    EXPECT_EQ(detector.EdgeCount(), 0u);
}

TEST_F(DeadlockDetectorTest, SelfLoopCycle) {
    TxnCategory cat;
    auto t1 = std::make_shared<Transaction>(1, cat);

    EXPECT_THROW(detector.AddEdge(t1, t1), std::invalid_argument);
}
