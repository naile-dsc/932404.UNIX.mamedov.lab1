import json
import os
import signal
import socket
import time

import redis


REDIS_HOST = os.getenv("REDIS_HOST", "broker")
REDIS_PORT = int(os.getenv("REDIS_PORT", "6379"))
TASK_QUEUE = "vin_tasks"
JOB_TTL_SECONDS = 3600
WORKER_ID = socket.gethostname()

TRANSLITERATION = {
    "0": 0, "1": 1, "2": 2, "3": 3, "4": 4,
    "5": 5, "6": 6, "7": 7, "8": 8, "9": 9,
    "A": 1, "B": 2, "C": 3, "D": 4, "E": 5, "F": 6, "G": 7, "H": 8,
    "J": 1, "K": 2, "L": 3, "M": 4, "N": 5, "P": 7, "R": 9,
    "S": 2, "T": 3, "U": 4, "V": 5, "W": 6, "X": 7, "Y": 8, "Z": 9,
}

WEIGHTS = [8, 7, 6, 5, 4, 3, 2, 10, 0, 9, 8, 7, 6, 5, 4, 3, 2]

REGIONS = {
    "1": "USA", "2": "Canada", "3": "Mexico", "4": "USA", "5": "USA",
    "J": "Japan", "K": "South Korea", "L": "China",
    "S": "United Kingdom", "T": "Central Europe", "V": "France or Spain",
    "W": "Germany", "X": "Russia or CIS", "Y": "Northern Europe", "Z": "Italy",
}

MANUFACTURERS = {
    "1HG": "Honda", "1FA": "Ford", "1G1": "Chevrolet", "5YJ": "Tesla",
    "JH4": "Acura", "JTD": "Toyota", "JTE": "Toyota", "JN1": "Nissan",
    "KMH": "Hyundai", "KNA": "Kia",
    "WBA": "BMW", "WBS": "BMW M", "WDD": "Mercedes-Benz",
    "WAU": "Audi", "WVW": "Volkswagen", "WP0": "Porsche",
    "XTA": "Lada", "ZFF": "Ferrari",
}

MODEL_YEARS = {
    "1": 2001, "2": 2002, "3": 2003, "4": 2004, "5": 2005,
    "6": 2006, "7": 2007, "8": 2008, "9": 2009,
    "A": 2010, "B": 2011, "C": 2012, "D": 2013, "E": 2014,
    "F": 2015, "G": 2016, "H": 2017, "J": 2018, "K": 2019,
    "L": 2020, "M": 2021, "N": 2022, "P": 2023, "R": 2024,
    "S": 2025, "T": 2026,
}

running = True


def handle_stop_signal(signum, frame):
    global running
    running = False


def validate_vin_format(vin):
    if len(vin) != 17:
        return False, "VIN must be exactly 17 characters long"
    for char in vin:
        if char not in TRANSLITERATION:
            return False, f"Invalid character '{char}' in VIN"
    return True, "ok"


def calculate_check_digit(vin):
    total = sum(TRANSLITERATION[char] * weight for char, weight in zip(vin, WEIGHTS))
    remainder = total % 11
    return "X" if remainder == 10 else str(remainder)


def calculate_transport_tax(power_hp):
    if power_hp <= 0:
        return 0
    if power_hp <= 100:
        rate = 12
    elif power_hp <= 150:
        rate = 35
    elif power_hp <= 200:
        rate = 50
    elif power_hp <= 250:
        rate = 75
    else:
        rate = 150
    return int(round(power_hp * rate))


def classify_dynamics(hp_per_ton):
    if hp_per_ton is None:
        return "unknown"
    if hp_per_ton < 80:
        return "city"
    if hp_per_ton < 130:
        return "standard"
    if hp_per_ton < 200:
        return "dynamic"
    return "sport"


def analyze_vehicle(task):
    vin = task["vin"].strip().upper()
    power_hp = task["power_hp"]
    weight_kg = task["weight_kg"]

    format_valid, format_reason = validate_vin_format(vin)

    if format_valid:
        expected_check = calculate_check_digit(vin)
        actual_check = vin[8]
        check_digit_valid = actual_check == expected_check
        region = REGIONS.get(vin[0], "Other")
        manufacturer = MANUFACTURERS.get(vin[:3], f"Unknown ({vin[:3]})")
        model_year = MODEL_YEARS.get(vin[9])
    else:
        expected_check = None
        actual_check = None
        check_digit_valid = False
        region = None
        manufacturer = None
        model_year = None

    power_kw = round(power_hp * 0.7355, 1) if power_hp > 0 else None
    hp_per_ton = round(power_hp / (weight_kg / 1000.0), 1) if power_hp > 0 and weight_kg > 0 else None

    return {
        "vin": vin,
        "format_valid": format_valid,
        "format_reason": format_reason,
        "check_digit_valid": check_digit_valid,
        "expected_check_digit": expected_check,
        "actual_check_digit": actual_check,
        "region": region,
        "manufacturer": manufacturer,
        "model_year": model_year,
        "power_hp": power_hp,
        "power_kw": power_kw,
        "weight_kg": weight_kg,
        "specific_power_hp_per_ton": hp_per_ton,
        "dynamics_class": classify_dynamics(hp_per_ton),
        "estimated_tax_rub": calculate_transport_tax(power_hp),
        "worker_id": WORKER_ID,
    }


def process_task(client, raw_task):
    task = json.loads(raw_task)
    delay_sec = task.get("delay_sec", 0.0)
    if delay_sec > 0:
        time.sleep(delay_sec)

    result = analyze_vehicle(task)
    job_id = task["job_id"]
    task_index = str(task["index"])

    results_key = f"job:{job_id}:results"
    workers_key = f"job:{job_id}:workers"
    meta_key = f"job:{job_id}:meta"

    pipe = client.pipeline()
    pipe.hset(results_key, task_index, json.dumps(result))
    pipe.expire(results_key, JOB_TTL_SECONDS)
    pipe.hincrby(workers_key, WORKER_ID, 1)
    pipe.expire(workers_key, JOB_TTL_SECONDS)
    pipe.hincrby("stats:workers", WORKER_ID, 1)
    pipe.hincrby(meta_key, "completed", 1)
    pipe.hget(meta_key, "total")
    responses = pipe.execute()

    completed = int(responses[-2])
    total = int(responses[-1]) if responses[-1] is not None else 0

    if total > 0 and completed >= total:
        client.hset(meta_key, mapping={
            "status": "done",
            "finished_at": str(time.time()),
        })

    print(f"Worker {WORKER_ID} processed job {job_id} task {task_index} ({result['vin']})", flush=True)


def main():
    signal.signal(signal.SIGTERM, handle_stop_signal)
    signal.signal(signal.SIGINT, handle_stop_signal)

    client = redis.Redis(host=REDIS_HOST, port=REDIS_PORT, decode_responses=True)
    print(f"Worker {WORKER_ID} started", flush=True)

    while running:
        try:
            item = client.blpop(TASK_QUEUE, timeout=1)
            if item is None:
                continue
            _, raw_task = item
            process_task(client, raw_task)
        except redis.exceptions.RedisError as error:
            print(f"Worker {WORKER_ID} broker error: {error}", flush=True)
            time.sleep(1)
        except Exception as error:
            print(f"Worker {WORKER_ID} task error: {error}", flush=True)

    print(f"Worker {WORKER_ID} stopped cleanly", flush=True)


if __name__ == "__main__":
    main()
