#!/usr/bin/env python3
"""ROS 2 echo reply node for step7 QoS latency measurement.

Subscribes to /qos_eval and replies on /qos_eval_reply with
"[ECHO] <request>", keeping the board's "#<sequence> T:<tx_us>" unchanged.

QOS_REPLY_RELIABILITY selects RELIABLE (default) or BEST_EFFORT; use the
same mode as the board firmware (MROS2_QOS_MODE).
"""

import os

import rclpy
from rclpy.node import Node
from rclpy.duration import Duration
from rclpy.qos import (
    QoSProfile,
    ReliabilityPolicy,
    DurabilityPolicy,
    HistoryPolicy,
    LivelinessPolicy,
)
from rclpy.executors import ExternalShutdownException
from std_msgs.msg import String
import time


class EchoReplyNode(Node):
    def __init__(self):
        super().__init__('echo_reply_node')

        reliability_label = os.environ.get(
            'QOS_REPLY_RELIABILITY', 'RELIABLE'
        ).upper()
        reliability_by_label = {
            'RELIABLE': ReliabilityPolicy.RELIABLE,
            'BEST_EFFORT': ReliabilityPolicy.BEST_EFFORT,
        }
        try:
            reliability = reliability_by_label[reliability_label]
        except KeyError as exc:
            raise ValueError(
                'QOS_REPLY_RELIABILITY must be RELIABLE or BEST_EFFORT'
            ) from exc

        # Use one mode for both directions so endpoint compatibility is explicit.
        common = dict(
            history=HistoryPolicy.KEEP_LAST,
            depth=5,
            reliability=reliability,
            durability=DurabilityPolicy.VOLATILE,
        )
        sub_timing = {}
        pub_timing = {}
        if reliability == ReliabilityPolicy.RELIABLE:
            # Like the board, finite timing policies are used only in the
            # Reliable mode. The board offers a 100 ms deadline on /qos_eval
            # and requests 100 ms on /qos_eval_reply; matching both shows the
            # deadline is advertised as 100 ms.
            deadline = Duration(seconds=0, nanoseconds=100_000_000)
            sub_timing = dict(deadline=deadline)
            pub_timing = dict(
                deadline=deadline,
                lifespan=Duration(seconds=2),
                # The board's reply reader requests an AUTOMATIC lease of
                # 3000 ms. A writer that offers no lease (infinite) does not
                # match it.
                liveliness=LivelinessPolicy.AUTOMATIC,
                liveliness_lease_duration=Duration(seconds=1),
            )
        self.sub = self.create_subscription(
            String, '/qos_eval', self.callback,
            QoSProfile(**common, **sub_timing))
        self.pub = self.create_publisher(
            String, '/qos_eval_reply', QoSProfile(**common, **pub_timing))

        self.count = 0
        self.get_logger().info(
            'Echo reply node started, listening on /qos_eval, '
            f'reply={reliability_label}')

    def callback(self, msg):
        # Keep the request unchanged: the board reads its own sequence number
        # and send time from it to find losses, duplicates and the RTT.
        reply = String()
        reply.data = f'[ECHO] {msg.data}'
        self.pub.publish(reply)
        self.count += 1

        if self.count <= 3 or self.count % 10 == 0:
            self.get_logger().info(f'Echo replies sent: {self.count}')


def main():
    rclpy.init()
    node = EchoReplyNode()
    try:
        rclpy.spin(node)
    except (KeyboardInterrupt, ExternalShutdownException):
        pass
    finally:
        node.destroy_node()
        if rclpy.ok():
            rclpy.shutdown()


if __name__ == '__main__':
    main()
