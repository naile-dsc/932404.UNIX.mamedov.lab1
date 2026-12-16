import json
import os
import time
import uuid

from flask import Flask, jsonify, request
import redis


REDIS_HOST = os.getenv("REDIS_HOST", "broker")
REDIS_PORT = int(os.getenv("REDIS_PORT", "6379"))
TASK_QUEUE = "vin_tasks"
JOB_TTL_SECONDS = 3600

app = Flask(__name__)
app.json.ensure_ascii = False

broker = redis.Redis(host=REDIS_HOST, port=REDIS_PORT, decode_responses=True)


def parse_delay(raw_value):
    try:
        delay = float(raw_value)
    except (TypeError, ValueError):
        return 0.5
    return max(0.0, min(delay, 5.0))


def parse_non_negative_number(raw_value):
    try:
        value = float(raw_value)
    except (TypeError, ValueError):
        return 0.0
    return max(0.0, value)


@app.route("/health", methods=["GET"])
def health():
    try:
        broker.ping()
        return jsonify({"status": "ok", "broker": "connected"}), 200
    except redis.exceptions.RedisError as error:
        return jsonify({"status": "error", "details": str(error)}), 503


@app.route("/jobs", methods=["POST"])
def create_job():
    payload = request.get_json(silent=True)
    if not isinstance(payload, dict):
        return jsonify({"error": "JSON object expected"}), 400

    vehicles = payload.get("vehicles")
    if not isinstance(vehicles, list) or len(vehicles) == 0:
        return jsonify({"error": "Field 'vehicles' must be a non-empty list"}), 400

    delay_sec = parse_delay(payload.get("delay_sec", 0.5))
    normalized_tasks = []

    for index, item in enumerate(vehicles):
        if not isinstance(item, dict) or not isinstance(item.get("vin"), str):
            return jsonify({"error": f"Item {index} must contain string field 'vin'"}), 400

        normalized_tasks.append({
            "index": index,
            "vin": item["vin"],
            "power_hp": parse_non_negative_number(item.get("power_hp", 0)),
            "weight_kg": parse_non_negative_number(item.get("weight_kg", 0)),
            "delay_sec": delay_sec,
        })

    job_id = uuid.uuid4().hex[:8]
    meta_key = f"job:{job_id}:meta"
    created_at = time.time()

    pipe = broker.pipeline()
    pipe.hset(meta_key, mapping={
        "status": "processing",
        "total": str(len(normalized_tasks)),
        "completed": "0",
        "created_at": str(created_at),
    })
    pipe.expire(meta_key, JOB_TTL_SECONDS)

    for task in normalized_tasks:
        task["job_id"] = job_id
        pipe.rpush(TASK_QUEUE, json.dumps(task))

    pipe.execute()

    return jsonify({
        "job_id": job_id,
        "status": "processing",
        "total_tasks": len(normalized_tasks),
    }), 202


@app.route("/jobs/<job_id>", methods=["GET"])
def get_job(job_id):
    meta_key = f"job:{job_id}:meta"
    meta = broker.hgetall(meta_key)
    if not meta:
        return jsonify({"error": "Job not found"}), 404

    raw_results = broker.hgetall(f"job:{job_id}:results")
    ordered_results = [
        json.loads(raw_results[key])
        for key in sorted(raw_results.keys(), key=int)
    ]

    raw_workers = broker.hgetall(f"job:{job_id}:workers")
    workers_distribution = {
        worker_id: int(count)
        for worker_id, count in sorted(raw_workers.items())
    }

    created_at = float(meta["created_at"])
    end_time = float(meta["finished_at"]) if "finished_at" in meta else time.time()
    elapsed_seconds = round(end_time - created_at, 3)

    return jsonify({
        "job_id": job_id,
        "status": meta["status"],
        "completed": int(meta["completed"]),
        "total": int(meta["total"]),
        "elapsed_seconds": elapsed_seconds,
        "workers": workers_distribution,
        "results": ordered_results,
    }), 200


@app.route("/stats", methods=["GET"])
def get_stats():
    raw_workers = broker.hgetall("stats:workers")
    workers = {
        worker_id: int(count)
        for worker_id, count in sorted(raw_workers.items())
    }
    return jsonify({
        "queue_length": broker.llen(TASK_QUEUE),
        "total_processed": sum(workers.values()),
        "workers": workers,
    }), 200


if __name__ == "__main__":
    app.run(host="0.0.0.0", port=8000, threaded=True)
