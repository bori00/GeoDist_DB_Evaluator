//
// Created by bori on 6/16/26.
//

#pragma once

namespace reliability {

class AbstractEnvironment {
public:
    virtual ~AbstractEnvironment() = default;
};

class IndependentNodesEnvironment : public AbstractEnvironment {
public:
    IndependentNodesEnvironment(double failure_rate_years, double MTTR_years)
        : kTransientFailureRateYears(failure_rate_years), kMTTRYears(MTTR_years) {}

    const double kTransientFailureRateYears;
    const double kMTTRYears;
};

class DependentNodesEnvironment : public AbstractEnvironment {
public:
    DependentNodesEnvironment(double transient_failure_rate_years, double MTTR_years,
                              double AZ_failure_rate_years, double MTTR_AZ_years,
                              double region_failure_rate_years, double MTTR_region_years)
        : kTransientFailureRateYears(transient_failure_rate_years), kMTTRYears(MTTR_years),
          kAZFailureRateYears(AZ_failure_rate_years), kMTTRAZYears(MTTR_AZ_years),
          kRegionFailureRateYears(region_failure_rate_years), kMTTRRegionYears(MTTR_region_years) {}

    const double kTransientFailureRateYears;
    const double kMTTRYears;
    const double kAZFailureRateYears;
    const double kMTTRAZYears;
    const double kRegionFailureRateYears;
    const double kMTTRRegionYears;
};

}
