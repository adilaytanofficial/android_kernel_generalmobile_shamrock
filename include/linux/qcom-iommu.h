/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_QCOM_IOMMU_H
#define _LINUX_QCOM_IOMMU_H

#include <linux/types.h>

struct iommu_domain;

#if IS_ENABLED(CONFIG_QCOM_IOMMU)
int qcom_iommu_domain_defer_enable(struct iommu_domain *domain, bool defer);
int qcom_iommu_domain_enable(struct iommu_domain *domain);
#else
static inline int qcom_iommu_domain_defer_enable(struct iommu_domain *domain,
						 bool defer)
{
	return -EOPNOTSUPP;
}

static inline int qcom_iommu_domain_enable(struct iommu_domain *domain)
{
	return -EOPNOTSUPP;
}
#endif

#endif /* _LINUX_QCOM_IOMMU_H */
