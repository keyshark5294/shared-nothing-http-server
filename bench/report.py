import csv
from pathlib import Path
import sys


def table(rows):
    print("| Профиль | Потоки | Соединения | RPS | p50, мс | p99, мс | p99.9, мс | Ошибки | Ошибки / ответы, % | Пик, МиБ |")
    print("|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|")
    for row in rows:
        errors = sum(int(row[key]) for key in ("connect", "read", "write", "timeout", "status"))
        rate = 100 * errors / int(row["requests"])
        line = [row["profile"], row["threads"], row["clients"], round(float(row["rps"]))]
        line.extend(f"{int(row[key])/1000:.3f}" for key in ("p50_us", "p99_us", "p999_us"))
        line.extend([errors, f"{rate:.5f}", f"{int(row['peak_kib'])/1024:.1f}"])
        print("| " + " | ".join(map(str, line)) + " |")


def chart(rows, target):
    series = {}
    for row in rows:
        key = (row["profile"], int(row["clients"]))
        if key in series:
            raise ValueError("use one thread count and one sample per point")
        series[key] = row
    if len({(r["threads"], r["seconds"]) for r in rows}) != 1:
        raise ValueError("different threads or durations")
    colors = ["#18756f", "#2358a1", "#ae4d19"]
    sizes = [100, 1000, 10000]
    profiles = ["A · Health", "B · Чтение", "C · Запись", "D · Один ID", "E · Смесь"]
    svg = ['<svg xmlns="http://www.w3.org/2000/svg" width="1040" height="672" viewBox="0 0 1040 672">',
           '<rect width="1040" height="672" fill="#ffffff"/>',
           '<g font-family="DejaVu Sans, sans-serif" font-size="16" fill="#17344a">']

    def label(x, y, text, size=16):
        svg.append(f'<text x="{x}" y="{y}" font-size="{size}">{text}</text>')

    label(22, 38, f"HTTP/1.1   ·   N = {int(rows[0]['threads'])}   ·   {int(rows[0]['seconds'])} с на точку", 24)
    label(22, 78, "Соединения")
    for i, size in enumerate(sizes):
        x = 170 + i * 148
        svg.append(f'<rect x="{x}" y="64" width="17" height="15" fill="{colors[i]}"/>')
        label(x + 25, 78, f"{size:,}".replace(",", " "))
    for x, field, title in [(170, "rps", "Тысяч ответов в секунду"), (610, "p99_us", "Задержка p99, мс")]:
        label(x, 122, title, 19)
        maximum = max(float(r[field]) for r in rows) or 1
        for i, profile in enumerate(profiles):
            y = 148 + i * 103
            if x == 170:
                label(22, y + 42, profile)
            for j, size in enumerate(sizes):
                value = float(series[profile[0], size][field])
                width = 315 * value / maximum
                top = y + 26 * j
                svg.append(f'<rect x="{x}" y="{top}" width="{width:.2f}" height="17" fill="{colors[j]}"/>')
                label(x + width + 7, top + 14, f"{value/1000:.2f}", 14)
    svg.append("</g></svg>")
    target.write_text("\n".join(svg) + "\n", encoding="utf-8")


if __name__ == "__main__":
    with open(sys.argv[1], newline="", encoding="utf-8") as source:
        rows = list(csv.DictReader(source))
    table(rows)
    if len(sys.argv) > 2:
        chart(rows, Path(sys.argv[2]))
