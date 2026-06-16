//
// Created by bori on 6/16/26.
//

#pragma once

namespace reliability {

enum class EnvironmentType {
    IndepNodes,
    DepNodes
};

class AbstractEnvironment {
public:
    virtual ~AbstractEnvironment() = default;
    virtual EnvironmentType GetType() const = 0;
    virtual double GetMTTRYears() const = 0;
};

class IndepNodesEnvironment : public AbstractEnvironment {
public:
    IndepNodesEnvironment(double failure_rate_years, double MTTR_years)
        : kTransientFailureRateYears(failure_rate_years), kMTTRYears(MTTR_years) {}

    EnvironmentType GetType() const override { return EnvironmentType::IndepNodes; }
    double GetMTTRYears() const override { return kMTTRYears; }

    const double kTransientFailureRateYears;
    const double kMTTRYears;
};

class DepNodesEnvironment : public AbstractEnvironment {
public:
    DepNodesEnvironment(double transient_failure_rate_years, double MTTR_years,
                              double AZ_failure_rate_years, double MTTR_AZ_years,
                              double region_failure_rate_years, double MTTR_region_years)
        : kTransientFailureRateYears(transient_failure_rate_years), kMTTRYears(MTTR_years),
          kAZFailureRateYears(AZ_failure_rate_years), kMTTRAZYears(MTTR_AZ_years),
          kRegionFailureRateYears(region_failure_rate_years), kMTTRRegionYears(MTTR_region_years) {}

    EnvironmentType GetType() const override { return EnvironmentType::DepNodes; }
    double GetMTTRYears() const override { return kMTTRYears; }

    const double kTransientFailureRateYears;
    const double kMTTRYears;
    const double kAZFailureRateYears;
    const double kMTTRAZYears;
    const double kRegionFailureRateYears;
    const double kMTTRRegionYears;
};

}
