//
// Created by guofuming on 2024/5/14.
//

#ifndef SF_API_NONCOPYABLE_H
#define SF_API_NONCOPYABLE_H

class noncopyable
{
public:
    noncopyable(const noncopyable&) = delete;

    noncopyable& operator=(const noncopyable&) = delete;

protected:
    noncopyable() = default;

    ~noncopyable() = default;
};

#endif //SF_API_NONCOPYABLE_H
