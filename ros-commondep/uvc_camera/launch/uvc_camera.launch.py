# Starts the UVC camera node. The parameter names match usb_cam and v4l2_camera, so a launch file
# written for either of those is readable here without translation.
from launch import LaunchDescription
from launch.actions import DeclareLaunchArgument
from launch.substitutions import LaunchConfiguration
from launch_ros.actions import Node


def generate_launch_description():
    args = [
        # vendor_id/product_id/serial select a specific camera; device_index picks the Nth one
        # libuvc enumerates and is only consulted when none of those three is set. The ids are
        # strings so they can be written in hex, which is how they are usually quoted.
        DeclareLaunchArgument('vendor_id', default_value='0'),
        DeclareLaunchArgument('product_id', default_value='0'),
        DeclareLaunchArgument('serial', default_value=''),
        DeclareLaunchArgument('device_index', default_value='0'),
        DeclareLaunchArgument('image_width', default_value='640'),
        DeclareLaunchArgument('image_height', default_value='480'),
        DeclareLaunchArgument('framerate', default_value='30'),
        DeclareLaunchArgument('pixel_format', default_value='yuyv'),
        DeclareLaunchArgument('frame_id', default_value='camera'),
        DeclareLaunchArgument('camera_name', default_value='default_cam'),
        DeclareLaunchArgument('camera_info_url', default_value=''),
    ]
    return LaunchDescription(args + [
        Node(
            package='uvc_camera',
            executable='uvc_camera_node_exe',
            name='uvc_camera',
            output='screen',
            parameters=[{
                'vendor_id': LaunchConfiguration('vendor_id'),
                'product_id': LaunchConfiguration('product_id'),
                'serial': LaunchConfiguration('serial'),
                'device_index': LaunchConfiguration('device_index'),
                'image_width': LaunchConfiguration('image_width'),
                'image_height': LaunchConfiguration('image_height'),
                'framerate': LaunchConfiguration('framerate'),
                'pixel_format': LaunchConfiguration('pixel_format'),
                'frame_id': LaunchConfiguration('frame_id'),
                'camera_name': LaunchConfiguration('camera_name'),
                'camera_info_url': LaunchConfiguration('camera_info_url'),
            }],
        ),
    ])
