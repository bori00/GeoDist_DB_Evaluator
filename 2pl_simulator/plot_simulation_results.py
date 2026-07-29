#!/usr/bin/env python3
import sys
import os
import csv
import matplotlib.pyplot as plt

def main():
    if len(sys.argv) < 2:
        print("Usage: python3 plot_simulation_results.py <csv_filepath> [output_png_filepath]")
        sys.exit(1)

    csv_filepath = sys.argv[1]
    output_png = sys.argv[2] if len(sys.argv) > 2 else "2pl_latency_plot.png"

    if not os.path.exists(csv_filepath):
        print(f"Error: CSV file '{csv_filepath}' does not exist.")
        sys.exit(1)

    categories_data = {}
    with open(csv_filepath, mode='r', newline='') as f:
        reader = csv.DictReader(f)
        for row in reader:
            cat_idx = int(row['category_index'])
            bucket_start = float(row['bucket_start_ms'])
            avg_lat = float(row['avg_latency_ms'])
            completed = int(row['completed_count'])

            if cat_idx not in categories_data:
                categories_data[cat_idx] = {'bucket_starts': [], 'avg_latencies': [], 'completed': []}

            categories_data[cat_idx]['bucket_starts'].append(bucket_start)
            categories_data[cat_idx]['avg_latencies'].append(avg_lat)
            categories_data[cat_idx]['completed'].append(completed)

    plt.figure(figsize=(10, 6))
    colors = ['#1f77b4', '#ff7f0e', '#2ca02c', '#d62728', '#9467bd', '#8c564b']

    for cat_idx, data in sorted(categories_data.items()):
        color = colors[cat_idx % len(colors)]
        plt.plot(
            data['bucket_starts'],
            data['avg_latencies'],
            marker='o',
            linewidth=2,
            color=color,
            label=f'Category #{cat_idx}'
        )

    plt.title('2PL Simulation: Per-Category Average Latency per Time Bucket', fontsize=14, fontweight='bold')
    plt.xlabel('Bucket Start Time (ms)', fontsize=12)
    plt.ylabel('Average Latency (ms)', fontsize=12)
    plt.grid(True, linestyle='--', alpha=0.7)
    plt.legend(fontsize=11)
    plt.tight_layout()

    plt.savefig(output_png, dpi=300)
    print(f"Saved visualization plot to: {os.path.abspath(output_png)}")

if __name__ == "__main__":
    main()
